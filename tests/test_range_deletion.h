static litryn_editor_range_action_request
deletion_range_request(action_fixture *f, size_t first, size_t start, size_t last, size_t end)
{
    return (litryn_editor_range_action_request){
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .view = f->view,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f->source),
        .expected_length = litryn_source_length(f->source),
        .visual = {{LITRYN_EDITOR_VISUAL_RUN, first, start}, {LITRYN_EDITOR_VISUAL_RUN, last, end}},
        .operation = LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION};
}

static bool range_deletion_cases(void)
{
    const struct
    {
        const char *before, *after, *insert;
        size_t first, start, last, end, selected, length, edit_start, removed, post, post_run,
            post_offset;
        bool marker, prefix;
    } cases[] = {
        {"\\format{abcd}", "\\format{ad}", "", 0, 1, 0, 3, 9, 2, 9, 2, 9, 0, 1, false, true},
        {"a\\newline{}b", "ab", "", 1, 0, 1, 1, 1, 10, 1, 10, 1, 0, 1, false, true},
        {"a \r\n\\newline{}   b", "b", "", 0, 0, 1, 1, 0, 17, 0, 17, 0, 0, 0, false, false},
        {"a \r\n\\newline{}   b", "a", "", 1, 0, 2, 1, 1, 17, 1, 17, 1, 0, 1, false, true},
        {"a   \\newline{}   b", "ab", "", 1, 0, 1, 1, 1, 16, 1, 16, 1, 0, 1, false, true},
        {"\\newline{}\\newline{}", "\\blankline{}", "\\blankline{}", 0, 0, 1, 1, 0, 20, 0, 20, 0, 0,
         0, true, false},
        {"aa\\strong{b}cc", "ac", "", 0, 1, 2, 1, 1, 12, 1, 12, 1, 0, 1, false, true},
        {"a\\strong{bc}\\emph{de}f", "a\\strong{b}\\emph{e}f", "}\\emph{", 1, 1, 2, 1, 10, 9, 10, 9,
         10, 1, 1, false, true},
        {"\\strong{ab}cd", "\\strong{a}d", "}", 0, 1, 1, 1, 9, 3, 9, 3, 9, 0, 1, false, true},
        {"ab\\strong{cd}", "a\\strong{d}", "\\strong{", 0, 1, 1, 1, 1, 10, 1, 10, 1, 0, 1, false,
         true},
        {"abcdef", "abef", "", 0, 2, 0, 4, 2, 2, 2, 2, 2, 0, 2, false, true},
        {"abcdef", "cdef", "", 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 0, false, false},
        {"abcdef", "abcd", "", 0, 4, 0, 6, 4, 2, 4, 2, 4, 0, 4, false, true},
        {"a\\space{}\\space{}b", "ab", "", 1, 0, 2, 1, 1, 16, 1, 16, 1, 0, 1, false, true},
        {"a\\space{}\\space{}b", "a\\space{}b", "", 2, 0, 2, 1, 9, 8, 9, 8, 9, 1, 1, false, true},
        {"Hello   \n    world", "Helloworld", "", 1, 0, 1, 1, 5, 8, 5, 8, 5, 0, 5, false, true},
        {"Hello   \r\n    world", "Helloworld", "", 1, 0, 1, 1, 5, 9, 5, 9, 5, 0, 5, false, true},
        {"Hello   \r    world", "Helloworld", "", 1, 0, 1, 1, 5, 8, 5, 8, 5, 0, 5, false, true},
        {"a X b", "a \\space{}b", "\\space{}", 0, 2, 0, 3, 2, 1, 2, 2, 2, 0, 2, false, true},
        {"Hello world", "\\blankline{}", "\\blankline{}", 0, 0, 0, 11, 0, 11, 0, 11, 0, 0, 0, true,
         false},
        {"   Hello   ", "   \\blankline{}   ", "\\blankline{}", 0, 0, 0, 5, 3, 5, 3, 5, 3, 0, 0,
         true, false},
        {"A\n\nHello\n\nB", "A\n\n\\blankline{}\n\nB", "\\blankline{}", 1, 0, 1, 5, 3, 5, 3, 5, 3,
         1, 0, true, false},
        {"\\space{}\\space{}", "\\blankline{}", "\\blankline{}", 0, 0, 1, 1, 0, 16, 0, 16, 0, 0, 0,
         true, false},
        {"ae\xcc\x81zb", "ab", "", 0, 1, 0, 5, 1, 4, 1, 4, 1, 0, 1, false, true},
        {"a👩‍💻b", "ab", "", 0, 1, 0, 12, 1, 11, 1, 11, 1, 0, 1, false, true},
        {"a\\!b", "ab", "", 1, 0, 1, 1, 1, 2, 1, 2, 1, 0, 1, false, true},
        {"   abcdef   ", "   cdef   ", "", 0, 0, 0, 2, 3, 2, 3, 2, 3, 0, 0, false, false},
        {"ab\\space(\n-- [kee]\n thin)c", "a\\space(\n-- [kee]\n thin)c", "", 0, 1, 0, 2, 1, 1, 1,
         1, 1, 0, 1, false, true},
        {"x1. next", "1. next", "", 0, 0, 0, 1, 0, 1, 0, 1, 0, 0, 0, false, false},
        {"a\\strong{bc}d", "a\\strong{c}d", "", 1, 0, 1, 1, 9, 1, 9, 1, 9, 1, 0, false, false},
        {"a\\strong{bc}d", "ad", "", 1, 0, 1, 2, 9, 2, 1, 11, 1, 0, 1, false, true},
        {"\\strong{word}", "\\blankline{}", "\\blankline{}", 0, 0, 0, 4, 8, 4, 0, 13, 0, 0, 0, true,
         false},
        {"\\emph{\\strong{word}}", "\\blankline{}", "\\blankline{}", 0, 0, 0, 4, 14, 4, 0, 20, 0, 0,
         0, true, false},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
        for (size_t body = 0; body < 2; ++body)
        {
            char before[256];
            char after[256];
            snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", cases[c].before,
                     body ? "" : "");
            snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[c].after,
                     body ? "" : "");
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_range_action_request request = deletion_range_request(
                &f, cases[c].first, cases[c].start, cases[c].last, cases[c].end);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            litryn_editor_range_action_measurement work;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         &work) == LITRYN_OK);
            if (disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                fprintf(stderr, "range deletion case %zu body %zu capability %d\n", c, body,
                        capability);
            CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
            const size_t base = body ? 10u : 0u;
            CHECK(range.selection.start == base + cases[c].selected &&
                  range.selection.length == cases[c].length);
            const expected_edit edit = {base + cases[c].edit_start, cases[c].removed,
                                        cases[c].insert, strlen(cases[c].insert)};
            CHECK(expect_edits(plan, &edit, 1));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.kind == (cases[c].marker ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                                : LITRYN_AUTHORED_EDIT_POST_TEXT) &&
                  post.start == base + cases[c].post && post.length == 0 &&
                  post.start_affinity == (cases[c].prefix ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                          : LITRYN_AUTHORED_EDIT_BEFORE_NEXT) &&
                  post.end_affinity == post.start_affinity);
            CHECK(work.deletion.original.scalars_emitted > 0 &&
                  work.deletion.allocation_calls == 0 &&
                  work.deletion.text_buffer_bytes_copied == 0);
            CHECK(apply_roundtrip(
                &f, plan, after, strlen(after),
                (litryn_editor_visual_target){cases[c].marker ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                              : LITRYN_EDITOR_VISUAL_RUN,
                                              cases[c].post_run, cases[c].post_offset},
                NULL, NULL, NULL));
            CHECK(litryn_source_revision(f.source) == 2 &&
                  litryn_editor_view_block_count(f.view) ==
                      (cases[c].post_run == 1 && cases[c].marker ? 3u : 1u));
            if (cases[c].marker)
            {
                litryn_editor_view_block block;
                CHECK(litryn_editor_view_block_at(f.view, cases[c].post_run, &block) == LITRYN_OK &&
                      block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE && block.run_count == 0 &&
                      block.empty_insertion.start == base + cases[c].post &&
                      block.has_whole_origin && block.whole_origin.start == base + cases[c].post &&
                      block.whole_origin.length == 12);
                litryn_authored_node_info node;
                CHECK(litryn_authored_result_node(f.authored, block.owner, &node) == LITRYN_OK &&
                      node.child_count == 0 && node.issue_count == 0);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    return true;
}

static bool range_deletion_refusals(void)
{
    const struct
    {
        const char *source;
        size_t first, start, last, end;
    } cases[] = {
        {"ae\xcc\x81"
         "b",
         0, 1, 0, 2},
        {"ae\xcc\x81"
         "b",
         0, 2, 0, 4},
        {"a👩‍💻b", 0, 1, 0, 5},
        {"a\\strong{e\xcc\x81z}b", 1, 1, 1, 3},
        {"e\\strong{\xcc\x81z}", 1, 0, 1, 2},
        {"a\\strong{bc}d\xff", 1, 0, 1, 1},
        {"a\\strong{bc}de\xff", 1, 1, 2, 1},
        {"🇦\\strong{X}Y🇧", 1, 0, 2, 1},
        {"e\\strong{\xcc\x81z}b", 1, 0, 2, 1},
        {"a\\strong(\n-- [kee]\n){bc}de", 1, 0, 2, 1},
        {"🇦\\strong{X}🇧", 1, 0, 1, 1},
        {"a\\strong{\\space(\n-- [kee]\n thin)}b", 1, 0, 1, 1},
        {"a\\newline(\n-- [kee]\n)b", 1, 0, 1, 1},
        {"a\\newline{}\xcc\x81"
         "b",
         1, 0, 1, 1},
        {"a🇦X🇧b", 0, 5, 0, 6},
        {"ab\xffz", 0, 0, 0, 1},
        {"a\\space(\n-- [kee]\n thin)b", 1, 0, 1, 1},
        {"\\space(\n-- [kee]\n thin)", 0, 0, 0, 1},
        {"\\paragraph{abcd}", 0, 1, 0, 3},
        {"A\n\n\\call{xx}\n\nB", 0, 0, 2, 1},
        {"X\n\n\\call{xx}", 0, 0, 0, 1},
        {"X{body}", 0, 0, 0, 1},
        {"a\\space{}b", 1, 0, 1, 2},
        {"aéz", 0, 1, 0, 2},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_range_action_request request =
            deletion_range_request(&f, cases[i].first, cases[i].start, cases[i].last, cases[i].end);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, NULL);
        if (status == LITRYN_OK && disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            fprintf(stderr, "range refusal %zu accepted\n", i);
        CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT ||
              (status == LITRYN_OK && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED));
        CHECK(plan == NULL && source_equals(&f, cases[i].source, strlen(cases[i].source)) &&
              litryn_source_revision(f.source) == 1);
        fixture_destroy(&f);
    }
    return true;
}

static bool range_deletion_unicode(void)
{
    const struct
    {
        const char *source;
        size_t start, end;
        litryn_editor_delete_outcome expected;
    } cases[] = {
        {"abc", 0, 2, LITRYN_EDITOR_DELETE_SELECTED},
        {"ae\xcc\x81"
         "b",
         1, 2, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"a👩‍💻b", 1, 5, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"a\\space{}b", 2, 9, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"a\\!b", 1, 2, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"a\r\nb", 1, 2, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"a   \n   b", 2, 8, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"aéz", 1, 2, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY},
        {"abc\xff", 0, 1, LITRYN_EDITOR_DELETE_NONINTERACTIVE},
        {"abc\xc3", 0, 1, LITRYN_EDITOR_DELETE_NONINTERACTIVE},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_view_run run;
        litryn_editor_view_block block;
        CHECK(litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK &&
              litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK);
        const litryn_authored_paragraph_text_request request = {.source = f.source,
                                                                .syntax = f.syntax,
                                                                .result = f.authored,
                                                                .source_id = {SOURCE_ID},
                                                                .expected_revision = 1,
                                                                .expected_length =
                                                                    strlen(cases[i].source),
                                                                .paragraph = block.owner,
                                                                .text = run.text};
        litryn_authored_delete_domain domain;
        litryn_authored_edit_measurement ownership;
        litryn_authored_edit_capability capability;
        CHECK(litryn_authored_delete_domain_query(litryn_allocator_system(), &request, &domain,
                                                  &capability, &ownership) == LITRYN_OK &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE);
        litryn_editor_delete_selection selected;
        litryn_editor_delete_pass_measurement work;
        CHECK(litryn_editor_delete_validate_range(f.source, 1, f.authored, run.text, domain,
                                                  cases[i].start, cases[i].end, &selected,
                                                  &work) == LITRYN_OK &&
              selected.outcome == cases[i].expected);
        if (i == 0)
        {
            CHECK(work.bytes_decoded == 3 && work.scalars_emitted == 3);
            for (size_t bad = 0; bad < 4; ++bad)
            {
                memset(&selected, 0x23, sizeof(selected));
                litryn_editor_delete_selection saved = selected;
                memset(&work, 0x41, sizeof(work));
                litryn_editor_delete_pass_measurement saved_work = work;
                CHECK(litryn_editor_delete_validate_range(
                          bad == 0 ? NULL : f.source, bad == 1 ? 0 : 1, f.authored, run.text,
                          domain, bad == 2 ? 2 : 0, bad == 3 ? SIZE_MAX : 2, &selected,
                          &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(memcmp(&selected, &saved, sizeof(selected)) == 0 &&
                      memcmp(&work, &saved_work, sizeof(work)) == 0);
            }
        }
        fixture_destroy(&f);
    }
    return true;
}

static bool range_deletion_validation(void)
{
    action_fixture f;
    action_fixture other;
    CHECK(fixture_build(&f, "abcdef", 6) && fixture_build(&other, "abcdef", 6));
    for (size_t variant = 0; variant < 8; ++variant)
    {
        litryn_editor_range_action_request request = deletion_range_request(&f, 0, 2, 0, 4);
        if (variant == 0)
            request.operation = (litryn_editor_range_action_kind)99;
        if (variant == 1)
            request.source = other.source;
        if (variant == 2)
            request.result = other.authored;
        if (variant == 3)
            request.view = other.view;
        if (variant == 4)
            request.expected_revision = 0;
        if (variant == 5)
            request.source_id.value++;
        if (variant == 6)
            request.expected_length = 7;
        if (variant == 7)
        {
            request.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
            request.as.replace_literal.length = 1;
        }
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_editor_selection_range range;
        litryn_editor_selection_range saved_range;
        memset(&range, 0x31, sizeof(range));
        memcpy(&saved_range, &range, sizeof(range));
        litryn_editor_range_action_measurement work;
        litryn_editor_range_action_measurement saved;
        memset(&work, 0x65, sizeof(work));
        memcpy(&saved, &work, sizeof(work));
        litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, &work);
        CHECK(status ==
              (variant == 4 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&range, &saved_range, sizeof(range)) == 0 &&
              memcmp(&work, &saved, sizeof(work)) == 0);
    }
    /* A payloadless discriminator never reads another operation's union fields. */
    litryn_editor_range_action_request request = deletion_range_request(&f, 0, 2, 0, 4);
    memset(&request.as, 0xa7, sizeof(request.as));
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_selection_range range;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                 &disposition, &capability, &range,
                                                 NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_authored_text_edit_plan_destroy(plan);
    request.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
    request.as.replace_literal.bytes = NULL;
    request.as.replace_literal.length = 0;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                 &disposition, &capability, &range,
                                                 NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL);
    fixture_destroy(&other);
    fixture_destroy(&f);
    return true;
}

static bool range_deletion_lifetime(void)
{
    for (size_t variant = 0; variant < 6; ++variant)
    {
        const bool mixed = variant == 3;
        const bool full = variant == 1 || mixed;
        const char *before = variant == 5 ? "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{"
                                            "\\strong{\\strong{\\strong{ab}}}}}}}}}cd\r\n\r\nTail."
                             : variant == 4 ? "aa\\strong{b}cc\r\n\r\nTail."
                             : mixed        ? "He\\strong{llo}\r\n\r\nTail."
                             : full         ? "   Hello   \r\n\r\nTail."
                             : variant == 2 ? "a \r\n\\newline{}\r\n b\r\n\r\nTail."
                                            : "a\\space{}\\space{}b\r\n\r\nTail.";
        const char *after = variant == 5 ? "\\strong{\\strong{\\strong{\\strong{\\strong{\\strong{"
                                           "\\strong{\\strong{\\strong{a}}}}}}}}}d\r\n\r\nTail."
                            : variant == 4 ? "ac\r\n\r\nTail."
                            : mixed        ? "\\blankline{}\r\n\r\nTail."
                            : full         ? "   \\blankline{}   \r\n\r\nTail."
                                           : "ab\r\n\r\nTail.";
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
            litryn_editor_range_action_request request =
                variant == 5   ? deletion_range_request(&f, 0, 1, 1, 1)
                : variant == 4 ? deletion_range_request(&f, 0, 1, 2, 1)
                : mixed        ? deletion_range_request(&f, 0, 0, 1, 3)
                : full         ? deletion_range_request(&f, 0, 0, 0, 5)
                               : deletion_range_request(&f, 1, 0, variant == 2 ? 1 : 2, 1);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range = {0};
            litryn_editor_range_action_measurement work;
            test_allocator_state allocation = {0};
            litryn_result planned = litryn_editor_range_action_plan_create(
                test_allocator_make(&allocation), &request, &plan, &disposition, &capability,
                &range, &work);
            if (planned != LITRYN_OK || disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                fprintf(
                    stderr,
                    "range lifetime variant=%zu split=%zu status=%d disposition=%d capability=%d\n",
                    variant, split, planned, disposition, capability);
            CHECK(planned == LITRYN_OK && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
            const size_t attempts = allocation.attempts;
            litryn_authored_text_edit_plan_destroy(plan);
            for (size_t fail = 1; split == 1 && fail <= attempts; ++fail)
            {
                test_allocator_state state = {.fail_on_attempt = fail};
                plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
                disposition = LITRYN_AUTHORED_EDIT_NOOP;
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                litryn_editor_selection_range saved_range;
                memcpy(&saved_range, &range, sizeof(range));
                litryn_editor_range_action_measurement saved;
                memcpy(&saved, &work, sizeof(work));
                CHECK(litryn_editor_range_action_plan_create(
                          test_allocator_make(&state), &request, &plan, &disposition, &capability,
                          &range, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                      disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                      capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                      memcmp(&range, &saved_range, sizeof(range)) == 0 &&
                      memcmp(&work, &saved, sizeof(work)) == 0 && state.live_count == 0 &&
                      state.allocations == state.deallocations);
            }
            CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         &work) == LITRYN_OK &&
                  plan);
            if (split % 2 == 0)
                CHECK(apply_roundtrip(
                    &f, plan, after, strlen(after),
                    (litryn_editor_visual_target){full ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                       : LITRYN_EDITOR_VISUAL_RUN,
                                                  0, full ? 0u : 1u},
                    NULL, NULL, NULL));
            else
            {
                litryn_source *source = f.source;
                f.source = NULL;
                fixture_destroy(&f);
                bool changed;
                CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                      changed);
                unsigned char bytes[256];
                CHECK(litryn_source_copy(source, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                      memcmp(bytes, after, strlen(after)) == 0);
                litryn_source_destroy(source);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        action_fixture f;
        action_fixture frozen;
        CHECK(fixture_build(&f, before, strlen(before)) &&
              fixture_build(&frozen, before, strlen(before)));
        litryn_editor_range_action_request request =
            variant == 5   ? deletion_range_request(&f, 0, 1, 1, 1)
            : variant == 4 ? deletion_range_request(&f, 0, 1, 2, 1)
            : mixed        ? deletion_range_request(&f, 0, 0, 1, 3)
            : full         ? deletion_range_request(&f, 0, 0, 0, 5)
                           : deletion_range_request(&f, 1, 0, variant == 2 ? 1 : 2, 1);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range = {0};
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              plan);
        CHECK(immutable_transition(&f, &frozen, plan, after));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
        fixture_destroy(&frozen);
    }
    return true;
}

static bool range_deletion_work(bool full, bool hard_break)
{
    const struct
    {
        size_t owners, atoms, width;
    } cases[] = {{0, 2, 5},   {10, 2, 5},   {1000, 2, 5}, {0, 16, 5},
                 {0, 256, 5}, {0, 1024, 5}, {0, 2, 100},  {0, 2, 10000}};

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        const size_t owners = cases[c].owners;
        const size_t atoms = cases[c].atoms;
        const size_t width = cases[c].width;
        if (!full && (atoms > 16 || width > 100 || owners > 10))
            continue;
        const size_t spelling = hard_break ? 10u : 8u;
        const size_t length = owners * 7 + width + atoms * spelling + 1;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        for (size_t i = 0; i < owners; ++i)
            memcpy(bytes + i * 7, "Other\n\n", 7);
        memset(bytes + owners * 7, 'a', width);
        for (size_t i = 0; i < atoms; ++i)
            memcpy(bytes + owners * 7 + width + i * spelling,
                   hard_break ? "\\newline{}" : "\\space{}", spelling);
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
                litryn_editor_view_preparation_measurement work;
                CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view,
                                                            &current, &prepared,
                                                            &work) == LITRYN_OK);
                litryn_editor_view_destroy(f.view);
                f.view = prepared;
            }
            litryn_editor_range_action_request request =
                deletion_range_request(&f, owners + 1, 0, owners + atoms, 1);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            litryn_editor_range_action_measurement work;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         &work) == LITRYN_OK &&
                  plan);
            CHECK(work.deletion.original.bytes_decoded == width + 1 &&
                  work.deletion.original.scalars_emitted == width + atoms + 1 &&
                  work.deletion.surviving.bytes_decoded == width + 1 &&
                  work.deletion.allocation_calls == 0 &&
                  work.deletion.text_buffer_bytes_copied == 0);
            /* Owner growth cannot add planner scans. Selected-fragment work may
             * grow linearly; persistent point lookups retain their actual paths. */
            CHECK(work.authored_edit.authored_records_inspected +
                          work.deletion_ownership.authored_records_inspected <=
                      32 + 2 * atoms &&
                  work.authored_edit.context_bytes_inspected +
                          work.deletion_ownership.context_bytes_inspected <=
                      20 + width + atoms * spelling &&
                  work.authored_edit.allocation_calls + work.deletion_ownership.allocation_calls <=
                      24 &&
                  work.selection.endpoints[0].query.record_directory_nodes +
                          work.selection.endpoints[1].query.record_directory_nodes +
                          work.selection.extent.query.record_directory_nodes <=
                      5 * (3 * atoms + 1) &&
                  work.selection.endpoints[0].query.record_page_owners +
                          work.selection.endpoints[1].query.record_page_owners +
                          work.selection.extent.query.record_page_owners <=
                      5 * (3 * atoms + 1));
            printf("range delete hard_break=%d persistent=%zu owners=%zu atoms=%zu width=%zu "
                   "original=%zu "
                   "survivor=%zu fragments=%zu records=%zu source=%zu allocations=%zu "
                   "query_dirs=%zu query_pages=%zu mapping_passes=%zu mapping_bytes=%zu\n",
                   hard_break, persistent, owners, atoms, width,
                   work.deletion.original.bytes_decoded, work.deletion.surviving.bytes_decoded,
                   work.deletion.original.fragments_visited,
                   work.authored_edit.authored_records_inspected +
                       work.deletion_ownership.authored_records_inspected,
                   work.authored_edit.context_bytes_inspected +
                       work.deletion_ownership.context_bytes_inspected,
                   work.authored_edit.allocation_calls + work.deletion_ownership.allocation_calls,
                   work.selection.endpoints[0].query.record_directory_nodes +
                       work.selection.endpoints[1].query.record_directory_nodes +
                       work.selection.extent.query.record_directory_nodes,
                   work.selection.endpoints[0].query.record_page_owners +
                       work.selection.endpoints[1].query.record_page_owners +
                       work.selection.extent.query.record_page_owners,
                   work.selection.endpoints[0].query.literal_passes +
                       work.selection.endpoints[1].query.literal_passes +
                       work.selection.extent.query.literal_passes,
                   work.selection.endpoints[0].query.literal_bytes_inspected +
                       work.selection.endpoints[1].query.literal_bytes_inspected +
                       work.selection.extent.query.literal_bytes_inspected);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}
