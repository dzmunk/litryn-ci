static bool hard_break_separator_boundaries(void)
{
    for (size_t position = 1; position <= 2; ++position)
    {
        action_fixture f;
        CHECK(fixture_build(&f, "a b", 3));
        litryn_editor_view_block block;
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK &&
              litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK);
        const litryn_authored_paragraph_text_request direct = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = 3,
            .paragraph = block.owner,
            .text = run.text,
            .selection = {position, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(litryn_authored_line_break_plan_create(litryn_allocator_system(), &direct, &plan,
                                                     &disposition, &capability, NULL) == LITRYN_OK);
        CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
        CHECK(expect_edits(
            plan,
            &(expected_edit){1, 1, position == 1 ? "\\newline{}\\space{}" : "\\space{}\\newline{}",
                             18},
            1));
        litryn_authored_text_edit_plan_destroy(plan);
        litryn_editor_action_request action = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, position}, NULL, 0);
        action.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
        litryn_editor_action_capability action_capability;
        litryn_editor_action_resolution resolution;
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &action, &plan,
                                               &disposition, &action_capability, &capability,
                                               &resolution, NULL) == LITRYN_OK);
        CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
        CHECK(expect_edits(
            plan,
            &(expected_edit){1, 1, position == 1 ? "\\newline{}\\space{}" : "\\space{}\\newline{}",
                             18},
            1));
        CHECK(litryn_source_revision(f.source) == 1 && source_equals(&f, "a b", 3));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_separator_cases(void)
{
    const struct
    {
        const char *bytes;
        size_t run, before, after;
    } sequences[] = {{" ", 0, 1, 2},    {"      ", 1, 0, 1},    {"\t", 1, 0, 1},
                     {" \t ", 1, 0, 1}, {"\n", 1, 0, 1},        {"\r\n", 1, 0, 1},
                     {"\r", 1, 0, 1},   {"   \n    ", 1, 0, 1}, {" \r\n ", 0, 1, 2},
                     {"\n ", 1, 0, 1},  {" \n", 0, 1, 2}};

    for (size_t body = 0; body < 2; ++body)
        for (size_t i = 0; i < COUNT(sequences); ++i)
            for (size_t side = 0; side < 2; ++side)
            {
                char before[96];
                char after[96];
                const size_t base = body ? 10 : 0;
                const char *insert = side ? "\\space{}\\newline{}" : "\\newline{}\\space{}";
                snprintf(before, sizeof(before), "%sa%sb%s", body ? "\\document\n" : "",
                         sequences[i].bytes, body ? "" : "");
                snprintf(after, sizeof(after), "%sa%sb%s", body ? "\\document\n" : "", insert,
                         body ? "" : "");
                action_fixture f;
                CHECK(fixture_build(&f, before, strlen(before)) && block_text_equals(&f, 0, "a b"));
                litryn_editor_action_request request = insert_request(
                    &f,
                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, sequences[i].run,
                                                  side ? sequences[i].after : sequences[i].before},
                    NULL, 0);
                request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_editor_action_resolution resolution;
                litryn_editor_action_measurement work;
                CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
                CHECK(resolution.source_caret.position ==
                      base + 1 + (side ? strlen(sequences[i].bytes) : 0));
                CHECK(expect_edits(
                    plan, &(expected_edit){base + 1, strlen(sequences[i].bytes), insert, 18}, 1));
                litryn_authored_edit_caret post;
                CHECK(apply_roundtrip(
                    &f, plan, after, strlen(after),
                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, side ? 2 : 1, 1}, &post,
                    NULL, NULL));
                CHECK(post.position == base + (side ? 19 : 11) && post.revision == 2 &&
                      post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
                      litryn_editor_view_block_count(f.view) == 1 &&
                      litryn_editor_view_run_count(f.view) == 4 &&
                      block_text_equals(&f, 0, side ? "a \nb" : "a\n b"));
                for (size_t atom = 1; atom <= 2; ++atom)
                {
                    const bool hard = atom == (side ? 2u : 1u);
                    litryn_editor_view_run run;
                    CHECK(litryn_editor_view_run_at(f.view, atom, &run) == LITRYN_OK &&
                          run.fragment.kind == (hard ? LITRYN_AUTHORED_TEXT_HARD_BREAK
                                                     : LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE) &&
                          run.fragment.origin.start == base + 1 +
                                                           (atom == 1 ? 0
                                                            : side    ? 8
                                                                      : 10) &&
                          run.fragment.origin.length == (hard ? 10u : 8u));
                }
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }

    const struct
    {
        const char *before, *after, *insert, *display;
        size_t run, offset, start, removed, post, post_run;
    } neighbors[] = {
        {"\xc3\xa9 \xce\xbb", "\xc3\xa9\\newline{}\\space{}\xce\xbb", "\\newline{}\\space{}",
         "\xc3\xa9\n \xce\xbb", 0, 2, 2, 1, 12, 1},
        {"\xc3\xa9 \xce\xbb", "\xc3\xa9\\space{}\\newline{}\xce\xbb", "\\space{}\\newline{}",
         "\xc3\xa9 \n\xce\xbb", 0, 3, 2, 1, 20, 2},
        {"a\\space{} b", "a\\space{}\\newline{}\\space{}b", "\\newline{}\\space{}", "a \n b", 2, 0,
         9, 1, 19, 2},
        {"a \\space{}b", "a\\space{}\\newline{}\\space{}b", "\\space{}\\newline{}", "a \n b", 0, 2,
         1, 1, 19, 2},
        {"a\\space{}b", "a\\newline{}\\space{}b", "\\newline{}", "a\n b", 1, 0, 1, 0, 11, 1},
        {"a\\space{}b", "a\\space{}\\newline{}b", "\\newline{}", "a \nb", 1, 1, 9, 0, 19, 2},
        {"a\\newline{}x y", "a\\newline{}x\\newline{}\\space{}y", "\\newline{}\\space{}",
         "a\nx\n y", 2, 1, 12, 1, 22, 3},
        {"   ab", "   \\newline{}ab", "\\newline{}", "\nab", 0, 0, 3, 0, 13, 0},
        {"ab   ", "ab\\newline{}   ", "\\newline{}", "ab\n", 0, 2, 2, 0, 12, 1},
        {"a\\newline{}   ", "a\\newline{}\\newline{}   ", "\\newline{}", "a\n\n", 1, 1, 11, 0, 21,
         2},
        {"a\\space(\n-- [kee]\n thin) b", "a\\space(\n-- [kee]\n thin)\\newline{}\\space{}b",
         "\\newline{}\\space{}", "a\xe2\x80\x89\n b", 2, 0, 24, 1, 34, 2},
    };

    for (size_t i = 0; i < COUNT(neighbors); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, neighbors[i].before, strlen(neighbors[i].before)));
        litryn_editor_action_request request =
            insert_request(&f,
                           (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, neighbors[i].run,
                                                         neighbors[i].offset},
                           NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(expect_edits(plan,
                           &(expected_edit){neighbors[i].start, neighbors[i].removed,
                                            neighbors[i].insert, strlen(neighbors[i].insert)},
                           1));
        litryn_authored_edit_caret post;
        CHECK(apply_roundtrip(
            &f, plan, neighbors[i].after, strlen(neighbors[i].after),
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, neighbors[i].post_run, 1},
            &post, NULL, NULL));
        CHECK(post.position == neighbors[i].post &&
              post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
              block_text_equals(&f, 0, neighbors[i].display) &&
              litryn_editor_view_block_count(f.view) == 1);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_separator_refusals(void)
{
    const struct
    {
        const char *source;
        size_t position;
    } cases[] = {
        {"a      b", 2},        {"a      b", 6},       {"a \r\n b", 2},
        {"a \r\n b", 3},        {"a \r\n b", 4},       {"   ab", 0},
        {"   ab", 2},           {"ab   ", 3},          {"ab   ", 5},
        {"a\\newline{} b", 11}, {"a \\newline{}b", 1}, {"a\\space{} b", 3},
        {"a\\* b", 2},          {"\xc3\xa9 b", 1},     {"a \n-- [keep] \n b", 2},
        {"a \\strong{ b}", 1},  {"a {b}", 1},          {"a\\newline(1) b", 1},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_view_block block;
        litryn_authored_handle text;
        CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK &&
              litryn_authored_result_child(f.authored, block.owner, 0, &text) == LITRYN_OK);
        const litryn_authored_paragraph_text_request request = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = strlen(cases[i].source),
            .paragraph = block.owner,
            .text = text,
            .selection = {cases[i].position, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        const litryn_result status = litryn_authored_line_break_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, NULL);
        if (status != LITRYN_OK)
            fprintf(stderr, "separator refusal status %zu: %d\n", i, (int)status);
        CHECK(status == LITRYN_OK);
        if (plan != NULL)
            fprintf(stderr, "separator refusal %zu\n", i);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              litryn_source_revision(f.source) == 1 &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_separator_storage(void)
{
    const char *before = "a \r\n \t b";
    for (size_t side = 0; side < 2; ++side)
    {
        const char *after = side ? "a\\space{}\\newline{}b" : "a\\newline{}\\space{}b";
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
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, side ? 2 : 1}, NULL,
                0);
            request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
            CHECK(sweep_action_allocations(request));
            CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            if (split % 2 == 0)
                CHECK(apply_roundtrip(
                    &f, plan, after, 20,
                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, side ? 2 : 1, 1}, NULL,
                    NULL, NULL));
            else
            {
                litryn_source *source = f.source;
                f.source = NULL;
                fixture_destroy(&f);
                bool changed = false;
                char bytes[20];
                CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                      changed && litryn_source_copy(source, 4, 0, 20, bytes) == LITRYN_OK &&
                      memcmp(bytes, after, 20) == 0);
                litryn_source_destroy(source);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        action_fixture f;
        action_fixture frozen;
        CHECK(fixture_build(&f, before, strlen(before)) &&
              fixture_build_flat(&frozen, before, strlen(before)));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, side ? 2 : 1}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(immutable_transition(&f, &frozen, plan, after));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&frozen);
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_separator_association(void)
{
    action_fixture f;
    action_fixture other;
    CHECK(fixture_build(&f, "a b", 3) && fixture_build(&other, "a bc", 4));
    for (size_t variant = 0; variant < 8; ++variant)
    {
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
        if (variant == 0)
            request.source = other.source;
        if (variant == 1)
            request.syntax = other.syntax;
        if (variant == 2)
            request.result = other.authored;
        if (variant == 3)
            request.view = other.view;
        if (variant == 4)
            request.expected_revision = 2;
        if (variant == 5)
            request.source_id.value = 999;
        if (variant == 6)
            request.target.kind = (litryn_editor_visual_target_kind)99;
        if (variant == 7)
            request.expected_length = 99;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK;
        litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_resolution saved_resolution;
        memset(&resolution, 0x31, sizeof(resolution));
        memcpy(&saved_resolution, &resolution, sizeof(resolution));
        litryn_editor_action_measurement work;
        litryn_editor_action_measurement saved_work;
        memset(&work, 0x72, sizeof(work));
        memcpy(&saved_work, &work, sizeof(work));
        const litryn_result status = litryn_editor_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &edit_capability,
            &resolution, &work);
        if (status !=
            (variant == 4 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT))
            fprintf(stderr, "association variant %zu status %d\n", variant, (int)status);
        CHECK(status ==
              (variant == 4 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
              edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&resolution, &saved_resolution, sizeof(resolution)) == 0 &&
              memcmp(&work, &saved_work, sizeof(work)) == 0 && source_equals(&f, "a b", 3) &&
              litryn_source_revision(f.source) == 1);
    }
    fixture_destroy(&other);
    fixture_destroy(&f);
    return true;
}

static bool hard_break_projection(void)
{
    const struct
    {
        const char *source, *display;
        size_t runs;
    } cases[] = {
        {"a\\newline{}b", "a\nb", 3},
        {"a   \\newline{}   b", "a\nb", 3},
        {"a\n\\newline{}\n    b", "a\nb", 3},
        {"a\r\n\\newline{}\r\n\tb", "a\nb", 3},
        {"a\r\\newline{}\r b", "a\nb", 3},
        {"a\\newline{}\\newline{}b", "a\n\nb", 4},
        {"a\\newline{}   \\newline{}b", "a\n\nb", 4},
        {"\\newline{}", "\n", 1},
        {"a\\newline{}", "a\n", 2},
        {"   \\newline{}   ", "\n", 1},
        {"a\\space{}\\newline{}\\space{}b", "a \n b", 5},
        {"a \\strong{ \\newline{} b}", "a\nb", 3},
        {"\\emph{a }\\newline{}\\strong{ b}", "a\nb", 3},
        {"\\strong{\\newline{}}", "\n", 1},
        {"\\strong{a \n }\\newline{}b", "a\nb", 3},
        {"\\strong{\\newline{}   }", "\n", 1},
        {"a\xc2\xa0\\newline{}\xc2\xa0"
         "b",
         "a\xc2\xa0\n\xc2\xa0"
         "b",
         3},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        action_fixture flat;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)) &&
              fixture_build_flat(&flat, cases[i].source, strlen(cases[i].source)));
        CHECK(source_equals(&f, cases[i].source, strlen(cases[i].source)) &&
              litryn_editor_view_block_count(f.view) == 1);
        if (!block_text_equals(&f, 0, cases[i].display))
        {
            fprintf(stderr, "hard break projection %zu\n", i);
            return false;
        }
        CHECK(litryn_editor_view_run_count(f.view) == cases[i].runs &&
              oracle_equal(&f, cases[i].source, strlen(cases[i].source)));
        CHECK(editor_views_equal(f.view, flat.view, f.authored, flat.authored, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        const litryn_editor_view_request current = {f.source,    f.syntax, f.authored,
                                                    {SOURCE_ID}, 1,        strlen(cases[i].source)};
        litryn_editor_view *persistent = NULL;
        litryn_editor_view_preparation_measurement work;
        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view, &current,
                                                    &persistent, &work) == LITRYN_OK);
        CHECK(editor_views_equal(f.view, persistent, f.authored, f.authored, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        litryn_editor_view_destroy(persistent);
        fixture_destroy(&flat);
        fixture_destroy(&f);
    }

    const struct
    {
        const char *source;
        size_t run, origin, start, end;
    } mapping[] = {
        {"a\\newline{}b", 1, 1, 1, 11},
        {"a   \\newline{}   b", 1, 4, 1, 17},
        {"   \\newline{}   ", 0, 3, 3, 13},
        {"\\newline{}   \\newline{}", 0, 0, 0, 13},
    };

    for (size_t i = 0; i < COUNT(mapping); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, mapping[i].source, strlen(mapping[i].source)));
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(f.view, mapping[i].run, &run) == LITRYN_OK);
        CHECK(run.fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK && run.fragment.value == '\n' &&
              run.fragment.origin.start == mapping[i].origin && run.fragment.origin.length == 10);
        for (size_t p = mapping[i].start; p <= mapping[i].end; ++p)
            for (size_t side = 0; side < 2; ++side)
            {
                litryn_editor_caret_query_disposition disposition;
                litryn_editor_caret_reason reason;
                litryn_editor_caret_candidate candidate;
                litryn_editor_caret_query_measurement work;
                const litryn_authored_edit_caret caret = {{SOURCE_ID},
                                                          1,
                                                          p,
                                                          side ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                               : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                CHECK(litryn_editor_caret_query_source(
                          f.view, mapping[i].run, f.source, (litryn_source_id){SOURCE_ID}, 1,
                          strlen(mapping[i].source), caret, &disposition, &reason, &candidate,
                          &work) == LITRYN_OK);
                const bool boundary =
                    (p == mapping[i].start && side == 0) || (p == mapping[i].end && side == 1);
                CHECK((disposition == LITRYN_EDITOR_CARET_QUERY_FOUND) == boundary);
                CHECK(!boundary || candidate.display_byte_offset == side);
            }
        fixture_destroy(&f);
    }
    action_fixture formatted;
    CHECK(fixture_build(&formatted, "\\strong{a \n }\\newline{}b", 24));
    litryn_editor_caret_query_disposition disposition;
    litryn_editor_caret_reason reason;
    litryn_editor_caret_candidate candidate;
    CHECK(litryn_editor_caret_query_display(formatted.view, 0, formatted.source,
                                            (litryn_source_id){SOURCE_ID}, 1, 24, 1, &disposition,
                                            &reason, &candidate, NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_CARET_QUERY_FOUND && candidate.source.position == 9);
    litryn_editor_view_run marked;
    CHECK(litryn_editor_view_run_at(formatted.view, 0, &marked) == LITRYN_OK &&
          marked.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          marked.fragment.origin.start == 8);
    fixture_destroy(&formatted);
    CHECK(fixture_build(&formatted, "\\strong{\\newline{}}", 19));
    CHECK(litryn_editor_view_run_at(formatted.view, 0, &marked) == LITRYN_OK &&
          marked.fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK &&
          marked.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          marked.fragment.origin.start == 8 && marked.fragment.origin.length == 10);
    fixture_destroy(&formatted);
    CHECK(fixture_build(&formatted, "a\n\n\\newline{}\n\nb", 16));
    CHECK(litryn_editor_view_block_count(formatted.view) == 3 &&
          block_text_equals(&formatted, 1, "\n"));
    fixture_destroy(&formatted);
    CHECK(fixture_build(&formatted, "\\br", 3));
    litryn_editor_view_block unresolved;
    CHECK(litryn_editor_view_block_at(formatted.view, 0, &unresolved) == LITRYN_OK &&
          unresolved.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED && unresolved.run_count == 0);
    fixture_destroy(&formatted);
    return true;
}

static bool hard_break_actions(void)
{
    for (size_t body = 0; body < 2; ++body)
        for (size_t position = 0; position < 3; ++position)
        {
            char before[64];
            char after[64];
            snprintf(before, sizeof(before), "%sab%s", body ? "\\document\n" : "", body ? "" : "");
            snprintf(after, sizeof(after), "%s%s\\newline{}%s%s", body ? "\\document\n" : "",
                     position == 0   ? ""
                     : position == 1 ? "a"
                                     : "ab",
                     position == 0   ? "ab"
                     : position == 1 ? "b"
                                     : "",
                     body ? "" : "");
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, position}, NULL, 0);
            request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            const expected_edit edit = {(body ? 10u : 0u) + position, 0, "\\newline{}", 10};
            CHECK(expect_edits(plan, &edit, 1));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.start == (body ? 10u : 0u) + position + 10 &&
                  post.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            CHECK(apply_roundtrip(
                &f, plan, after, strlen(after),
                (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, position == 0 ? 0 : 1, 1},
                NULL, NULL, NULL));
            CHECK(litryn_editor_view_block_count(f.view) == 1);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }

    const struct
    {
        const char *before, *after;
        size_t run, offset, post_run, post_offset;
        bool forward;
    } deletes[] = {
        {"a\\newline{}b", "ab", 1, 1, 0, 1, false},
        {"a\\newline{}b", "ab", 1, 0, 0, 1, true},
        {"a   \\newline{}   b", "ab", 1, 1, 0, 1, false},
        {"a\\newline{}\\newline{}b", "a\\newline{}b", 1, 1, 0, 1, false},
        {"\\newline{}", "\\blankline{}", 0, 1, 0, 0, false},
    };

    for (size_t i = 0; i < COUNT(deletes); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, deletes[i].before, strlen(deletes[i].before)));
        litryn_editor_action_request request =
            insert_request(&f,
                           (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, deletes[i].run,
                                                         deletes[i].offset},
                           NULL, 0);
        request.kind = deletes[i].forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD
                                          : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        if (!create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work))
        {
            fprintf(stderr, "hard deletion %zu\n", i);
            return false;
        }
        CHECK(apply_roundtrip(
            &f, plan, deletes[i].after, strlen(deletes[i].after),
            (litryn_editor_visual_target){i == 4 ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                 : LITRYN_EDITOR_VISUAL_RUN,
                                          deletes[i].post_run, deletes[i].post_offset},
            NULL, NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_replacement(void)
{
    action_fixture f;
    const char *source = "a   \\newline{}   b";
    CHECK(fixture_build(&f, source, strlen(source)));
    const litryn_editor_range_action_request request = replacement_request(&f, 1, 0, 1, "X");
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_selection_range range;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                 &disposition, &capability, &range,
                                                 NULL) == LITRYN_OK &&
          plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED && range.selection.start == 1 &&
          range.selection.length == 16);
    const expected_edit edit = {1, 16, "X", 1};
    CHECK(expect_edits(plan, &edit, 1) &&
          apply_roundtrip(&f, plan, "aXb", 3,
                          (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}, NULL, NULL,
                          NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&f);
    return true;
}

static bool hard_break_lifetime(void)
{
    action_fixture f;
    action_fixture frozen;
    CHECK(fixture_build(&f, "ab", 2) && fixture_build_flat(&frozen, "ab", 2));
    litryn_editor_action_request request =
        insert_request(&f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL, 0);
    request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
    CHECK(sweep_action_allocations(request));
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement work;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
    CHECK(immutable_transition(&f, &frozen, plan, "a\\newline{}b"));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&frozen);
    fixture_destroy(&f);

    CHECK(fixture_build(&f, "ab", 2));
    request =
        insert_request(&f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL, 0);
    request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
    litryn_source *source = f.source;
    f.source = NULL;
    fixture_destroy(&f);
    CHECK(litryn_source_compact(source, 1) == LITRYN_OK);
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK && changed);
    char actual[12];
    CHECK(litryn_source_copy(source, 2, 0, 12, actual) == LITRYN_OK &&
          memcmp(actual, "a\\newline{}b", 12) == 0);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(source);
    return true;
}

static bool hard_break_refusals(void)
{
    const struct
    {
        const char *source;
        size_t run, offset;
        litryn_editor_action_kind kind;
    } cases[] = {
        {"a b\xff", 0, 1, LITRYN_EDITOR_ACTION_LINE_BREAK},
        {"\\strong{ab}", 0, 1, LITRYN_EDITOR_ACTION_LINE_BREAK},

        {"a\\space(\n-- [kee]\n thin)b", 1, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD},
        {"a\\newline{}\xcc\x81"
         "b",
         1, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD},
        {"a\n\\newline{}b", 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD},
        {"a\xff\\newline{}b", 1, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_action_request request = insert_request(
            &f,
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[i].run, cases[i].offset},
            NULL, 0);
        request.kind = cases[i].kind;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability edit_capability;
        litryn_editor_action_resolution resolution;
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                               &disposition, &capability, &edit_capability,
                                               &resolution, NULL) == LITRYN_OK);
        if (disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            fprintf(stderr, "hard refusal %zu\n", i);
        CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              litryn_source_revision(f.source) == 1 &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_validation(void)
{
    action_fixture f;
    CHECK(fixture_build(&f, "a b", 3));
    litryn_editor_view_block block;
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK &&
          litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK);
    const litryn_authored_paragraph_text_request original = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 3,
        .paragraph = block.owner,
        .text = run.text,
        .selection = {1, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    for (size_t i = 0; i < 5; ++i)
    {
        litryn_authored_paragraph_text_request request = original;
        if (i == 0)
            request.replacement_length = 1;
        if (i == 1)
            request.replacement = "X";
        if (i == 2)
            request.selection.start_affinity = (litryn_authored_edit_affinity)99;
        if (i == 3)
            request.selection.end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        if (i == 4)
            request.selection.length = 1;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_authored_edit_measurement work;
        litryn_authored_edit_measurement saved;
        memset(&work, 0x63, sizeof(work));
        memcpy(&saved, &work, sizeof(work));
        test_allocator_state allocation = {0};
        CHECK(litryn_authored_line_break_plan_create(test_allocator_make(&allocation), &request,
                                                     &plan, &disposition, &capability,
                                                     &work) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&saved, &work, sizeof(work)) == 0 && allocation.attempts == 0 &&
              source_equals(&f, "a b", 3) && litryn_source_revision(f.source) == 1);
    }
    fixture_destroy(&f);
    /* The source entry point has its own admission, even when a Content sibling
     * makes this Paragraph unavailable as a visual run. */
    CHECK(fixture_build(&f, "a {b}", 5));
    CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK);
    litryn_authored_handle text;
    CHECK(litryn_authored_result_child(f.authored, block.owner, 0, &text) == LITRYN_OK);
    litryn_authored_paragraph_text_request unsafe = original;
    unsafe.source = f.source;
    unsafe.syntax = f.syntax;
    unsafe.result = f.authored;
    unsafe.expected_length = 5;
    unsafe.paragraph = block.owner;
    unsafe.text = text;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(litryn_authored_line_break_plan_create(litryn_allocator_system(), &unsafe, &plan,
                                                 &disposition, &capability, NULL) == LITRYN_OK &&
          plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          source_equals(&f, "a {b}", 5));
    fixture_destroy(&f);
    return true;
}

static bool hard_break_whitespace_work(bool full)
{
    const size_t widths[] = {1, 16, 4096, 65536};
    for (size_t c = 0; c < (full ? COUNT(widths) : 2u); ++c)
    {
        const size_t width = widths[c];
        const size_t length = 2 * width + 14;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        bytes[0] = 'a';
        memset(bytes + 1, ' ', width);
        memcpy(bytes + 1 + width, "\r\n\\newline{}", 12);
        memset(bytes + 13 + width, ' ', width);
        bytes[length - 1] = 'b';
        action_fixture f;
        CHECK(fixture_build(&f, bytes, length) && block_text_equals(&f, 0, "a\nb") &&
              oracle_equal(&f, bytes, length));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        const expected_edit edit = {1, length - 2, "", 0};
        CHECK(expect_edits(plan, &edit, 1) && work.deletion.original.scalars_emitted == 3 &&
              work.deletion.surviving.scalars_emitted == 2 && work.caret_maps_built == 0 &&
              work.deletion.allocation_calls == 0);
        printf("hard break whitespace=%zu decoded=%zu source_copied=%zu source_inspected=%zu "
               "fragments=%zu allocations=%zu\n",
               2 * width + 2, work.deletion.original.bytes_decoded,
               work.authored_edit.source_bytes_copied, work.authored_edit.context_bytes_inspected,
               work.deletion.original.fragments_visited, work.authored_edit.allocation_calls);
        CHECK(apply_roundtrip(&f, plan, "ab", 2,
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL,
                              NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}

static bool hard_break_wrapper_work(bool full)
{
    const size_t counts[] = {1, 16, 256};
    for (size_t c = 0; c < (full ? COUNT(counts) : 2u); ++c)
    {
        const size_t count = counts[c];
        const size_t length = 12 + 10 * count;
        char *source = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
        source[0] = 'a';
        for (size_t i = 0; i < count; ++i)
            memcpy(source + 1 + 10 * i, "\\strong{ }", 10);
        memcpy(source + 1 + 10 * count, "\\newline{}b", 11);
        action_fixture f;
        CHECK(fixture_build(&f, source, length) && block_text_equals(&f, 0, "a\nb") &&
              oracle_equal(&f, source, length));
        const litryn_editor_view_measurement work = litryn_editor_view_measure(f.view);
        CHECK(work.profile_projections_attempted == 1 && work.runs_emitted == 3 &&
              work.profile_events_consumed <= 4 * count + 6);
        printf(
            "hard break wrappers=%zu profile_events=%zu fragments=%zu profile_bytes=%zu runs=%zu\n",
            count, work.profile_events_consumed, work.profile_fragments_consumed,
            work.transient_profile_allocated_bytes, work.runs_emitted);
        fixture_destroy(&f);
        litryn_deallocate(litryn_allocator_system(), source, length, 1);
    }
    return true;
}

static bool line_break_separator_work(bool full)
{
    const size_t owners[] = {0, 10, 1000};
    const size_t widths[] = {1, 16, 4096, 65536};
    for (size_t c = 0; c < (full ? 6u : 4u); ++c)
    {
        const size_t count = c < 3 ? owners[c] : 0;
        const size_t width = c < 3 ? 1 : widths[c - 2];
        if (!full && count > 10)
            continue;
        const size_t length = count * 7 + width + 2;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        for (size_t i = 0; i < count; ++i)
            memcpy(bytes + i * 7, "Other\n\n", 7);
        bytes[count * 7] = 'a';
        memset(bytes + count * 7 + 1, ' ', width);
        bytes[length - 1] = 'b';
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
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, count, 1}, NULL, 0);
            request.kind = LITRYN_EDITOR_ACTION_LINE_BREAK;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            const expected_edit edit = {count * 7 + 1, width, "\\newline{}\\space{}", 18};
            CHECK(expect_edits(plan, &edit, 1) && work.caret_maps_built == 0 &&
                  work.authored_edit.authored_records_inspected <= 32 &&
                  work.authored_edit.allocation_calls <= 24 &&
                  work.authored_edit.context_bytes_inspected <= width + 32);
            printf("line break separator persistent=%zu owners=%zu width=%zu records=%zu "
                   "source_copied=%zu inspected=%zu allocations=%zu emitted=18 dirs=%zu pages=%zu "
                   "profile_events=%zu profile_allocations=%zu profile_bytes=%zu\n",
                   persistent, count, width, work.authored_edit.authored_records_inspected,
                   work.authored_edit.source_bytes_copied,
                   work.authored_edit.context_bytes_inspected, work.authored_edit.allocation_calls,
                   work.caret_query.record_directory_nodes, work.caret_query.record_page_owners,
                   work.authored_edit.profile_events_inspected,
                   work.authored_edit.profile_allocation_calls,
                   work.authored_edit.profile_allocated_bytes);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}
