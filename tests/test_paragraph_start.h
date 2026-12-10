static bool paragraph_position_validation(void)
{
    for (size_t body = 0; body < 2; ++body)
    {
        for (size_t marker = 0; marker < 2; ++marker)
        {
            char source[64];
            snprintf(source, sizeof(source), "%s%s%s", body ? "\\document\n" : "",
                     marker ? "\\blankline{}" : "", body ? "" : "");
            fixture f;
            CHECK(build_fixture(&f, source, strlen(source)));
            litryn_authored_handle target = litryn_authored_handle_null();
            if (marker)
            {
                CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_BLANKLINE, body ? 10 : 0, 12, &target));
            }
            litryn_authored_text_edit_request valid = planner_request(
                &f, marker ? LITRYN_AUTHORED_EDIT_BLANKLINE : LITRYN_AUTHORED_EDIT_PARAGRAPH_START,
                target, body ? 10 : 0, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_BEFORE_NEXT, NULL, 0);
            litryn_authored_content_scope scope;
            CHECK(test_root_scope(&valid, &scope) == LITRYN_OK);
            valid.content_scope = &scope;
            for (size_t invalid = 0; invalid < 8; ++invalid)
            {
                litryn_authored_text_edit_request request = valid;
                if (invalid < 2)
                {
                    request.replacement_length = 1;
                }
                if (invalid == 2)
                {
                    request.target_kind = (litryn_authored_edit_target_kind)99;
                }
                if (invalid == 3)
                {
                    request.target_kind = LITRYN_AUTHORED_EDIT_TEXT;
                }
                if (invalid == 4)
                {
                    request.line_ending = (litryn_authored_edit_line_ending)99;
                }
                if (invalid == 5)
                {
                    request.line_ending = (litryn_authored_edit_line_ending)-1;
                }
                if (invalid == 6)
                {
                    request.selection.end_affinity = (litryn_authored_edit_affinity)99;
                }
                if (invalid == 7)
                {
                    request.content_scope = NULL; /* The session always names the Content. */
                }
                litryn_authored_text_edit_plan *plan =
                    (litryn_authored_text_edit_plan *)(uintptr_t)1;
                litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
                litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                litryn_authored_edit_measurement work;
                litryn_authored_edit_measurement saved;
                memset(&work, 0x37, sizeof(work));
                memcpy(&saved, &work, sizeof(saved));
                failing_allocator allocation = {0};
                CHECK(litryn_authored_paragraph_position_plan_create(
                          failing_allocator_make(&allocation), &request, invalid == 1, &plan,
                          &disposition, &capability, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                      disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                      capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                      memcmp(&work, &saved, sizeof(work)) == 0 && allocation.attempts == 0 &&
                      allocator_balanced(&allocation));
            }

            const struct
            {
                const char *bytes;
                size_t length;
                bool enter, supported;
            } cases[] = {{NULL, 0, false, false}, {"A", 1, false, true},
                         {"é", 2, false, true},   {"\xff", 1, false, false},
                         {"\n", 1, false, true},  {"\x01", 1, false, false},
                         {NULL, 0, true, true},   {"\xff", 1, true, true}};

            for (size_t i = 0; i < COUNT(cases); ++i)
            {
                litryn_authored_text_edit_request request = valid;
                request.replacement = cases[i].bytes;
                request.replacement_length = cases[i].length;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                CHECK(litryn_authored_paragraph_position_plan_create(
                          litryn_allocator_system(), &request, cases[i].enter, &plan, &disposition,
                          &capability, NULL) == LITRYN_OK);
                CHECK(cases[i].supported
                          ? plan != NULL && capability == LITRYN_AUTHORED_EDIT_CAPABLE
                          : plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
                litryn_authored_text_edit_plan_destroy(plan);
            }
            CHECK(litryn_source_revision(f.source) == 1 &&
                  source_is(f.source, source, strlen(source)));
            CHECK(blankline_view_oracle(&f));
            destroy_fixture(&f);
        }
    }
    return true;
}

/* Source-derived gap facts, exact planner transactions, and independent cold oracles. */
static bool paragraph_start_plans(void)
{
    static const struct
    {
        const char *before, *payload, *after, *encoded;
        size_t position, caret, paragraphs;
        bool enter;
    } cases[] = {
        {"", "Hello", "Hello", "Hello", 0, 5, 1, false},
        {"\xef\xbb\xbf", "Hello", "\xef\xbb\xbfHello", "Hello", 3, 8, 1, false},
        {"Hello\n\n", "World", "Hello\n\nWorld", "World", 7, 12, 2, false},
        {"Hello\r\n\r\n", "X", "Hello\r\n\r\nX", "X", 9, 10, 2, false},
        {"Hello\r\r", " ", "Hello\r\r\\space{}", "\\space{}", 7, 15, 2, false},
        {"Hello\n\n", "  ", "Hello\n\n\\space{}\\space{}", "\\space{}\\space{}", 7, 23, 2, false},
        {" \t\n\n", "é", " \t\n\né", "é", 4, 6, 1, false},
        {"", "\\blankline()", "\\\\blankline()", "\\\\blankline()", 0, 13, 1, false},
        {"Hello\n\n", "", "Hello\n\n\\blankline{}\n\n", "\\blankline{}\n\n", 7, 21, 2, true},
        {"\\blankline{}", "New", "\\blankline{}\n\nNew", "\n\nNew", 12, 17, 2, false},
        {"First.\n\nLast.", "New", "First.\n\nNew\n\nLast.", "New\n\n", 8, 11, 3, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t body = 0; body < 2; ++body)
        {
            for (size_t storage = 0; storage < 3; ++storage)
            {
                if (body && (unsigned char)cases[i].before[0] == 0xef)
                {
                    continue; /* BOM is source-initial only. */
                }
                char input[256];
                char expected[256];
                /* Compact body avoids adding incidental source padding to EOF gaps. */
                snprintf(input, sizeof(input), "%s%s%s", body ? "\\document\n" : "",
                         cases[i].before, body ? "" : "");
                snprintf(expected, sizeof(expected), "%s%s%s", body ? "\\document\n" : "",
                         cases[i].after, body ? "" : "");
                fixture f;
                CHECK(boundary_fixture(&f, input, strlen(input), input[0] == 0 ? 0 : storage));
                const size_t base = body ? 10u : 0u;
                litryn_authored_text_edit_request request = planner_request(
                    &f, LITRYN_AUTHORED_EDIT_PARAGRAPH_START, litryn_authored_handle_null(),
                    base + cases[i].position, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                    LITRYN_AUTHORED_EDIT_BEFORE_NEXT, cases[i].payload, strlen(cases[i].payload));
                litryn_authored_content_scope scope;
                CHECK(test_root_scope(&request, &scope) == LITRYN_OK);
                request.content_scope = &scope;
                litryn_authored_paragraph_gap gap;
                litryn_authored_edit_capability capability;
                litryn_authored_edit_measurement work;
                CHECK(litryn_authored_paragraph_gap_query(&request, true, base + cases[i].position,
                                                          &gap, &capability, &work) == LITRYN_OK &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      gap.position == base + cases[i].position && gap.start <= gap.position &&
                      gap.position == gap.end);
                CHECK(work.allocation_calls == 0);
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                CHECK(litryn_authored_paragraph_position_plan_create(
                          litryn_allocator_system(), &request, cases[i].enter, &plan, &disposition,
                          &capability, &work) == LITRYN_OK &&
                      disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE);
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 1);
                litryn_source_edit edit;
                CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK &&
                      edit.start == base + cases[i].position && edit.delete_length == 0 &&
                      edit.insert_length == strlen(cases[i].encoded) &&
                      memcmp(edit.insert, cases[i].encoded, edit.insert_length) == 0);
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                      post.kind == (cases[i].enter ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                                   : LITRYN_AUTHORED_EDIT_POST_TEXT) &&
                      post.start == base + cases[i].caret && post.length == 0 &&
                      post.start_affinity == (cases[i].enter
                                                  ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                  : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
                CHECK(apply_owned_plan(&f, plan, expected, strlen(expected), NULL));
                CHECK(blankline_view_oracle(&f) &&
                      expect_supported_body_blocks(&f, cases[i].paragraphs));
                CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
                litryn_authored_text_edit_plan_destroy(plan);
                destroy_fixture(&f);
            }
        }
    }

    const struct
    {
        const char *source;
        size_t position;
    } misses[] = {{"Hello", 5},
                  {"Hello", 0},
                  {"Hello\r\n\r\n", 6},
                  {"Hello\r\n\r\n", 8},
                  {"   Hello", 3},
                  {"Hello   ", 5},
                  {"\\paragraph{   }", 11},
                  {"\\strong{Hello}", 8},
                  {"Hello\n-- keep\n\n", 15},
                  {"\\document{", 10},
                  {"\\document\n\\blankline(3) ", 10},
                  {"\\document\na {b} ", 12},
                  {"\\tokens(key: hidden)\n\n", 22}};

    for (size_t i = 0; i < COUNT(misses); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, misses[i].source, strlen(misses[i].source)));
        litryn_authored_text_edit_request request =
            planner_request(&f, LITRYN_AUTHORED_EDIT_PARAGRAPH_START, litryn_authored_handle_null(),
                            misses[i].position, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "X", 1);
        litryn_authored_content_scope scope;
        CHECK(test_root_scope(&request, &scope) == LITRYN_OK);
        request.content_scope = &scope;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(litryn_authored_paragraph_position_plan_create(litryn_allocator_system(), &request,
                                                             false, &plan, &disposition,
                                                             &capability, NULL) == LITRYN_OK &&
              plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        CHECK(litryn_source_revision(f.source) == 1 &&
              source_is(f.source, misses[i].source, strlen(misses[i].source)));
        destroy_fixture(&f);
    }
    return true;
}

static bool paragraph_start_lifetime(void)
{
    fixture f;
    CHECK(boundary_fixture(&f, "Hello\n\n", 7, 1));
    char payload[] = "World";
    litryn_authored_text_edit_request request = planner_request(
        &f, LITRYN_AUTHORED_EDIT_PARAGRAPH_START, litryn_authored_handle_null(), 7, 0,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, payload, 5);
    litryn_authored_content_scope scope;
    CHECK(test_root_scope(&request, &scope) == LITRYN_OK);
    request.content_scope = &scope;
    failing_allocator success = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(litryn_authored_paragraph_position_plan_create(failing_allocator_make(&success), &request,
                                                         false, &plan, &disposition, &capability,
                                                         NULL) == LITRYN_OK &&
          plan != NULL);
    size_t attempts = success.attempts;
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(attempts >= 3 && allocator_balanced(&success));
    for (size_t ordinal = 1; ordinal <= attempts; ++ordinal)
    {
        failing_allocator state = {.fail_on_attempt = ordinal};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        disposition = LITRYN_AUTHORED_EDIT_NOOP;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_authored_edit_measurement measurement = {.context_bytes_inspected = SIZE_MAX};
        CHECK(litryn_authored_paragraph_position_plan_create(
                  failing_allocator_make(&state), &request, false, &plan, &disposition, &capability,
                  &measurement) == LITRYN_ERROR_OUT_OF_MEMORY &&
              plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              measurement.context_bytes_inspected == SIZE_MAX && allocator_balanced(&state));
    }
    CHECK(litryn_authored_paragraph_position_plan_create(litryn_allocator_system(), &request, false,
                                                         &plan, &disposition, &capability,
                                                         NULL) == LITRYN_OK);
    memset(payload, 'Q', 5);
    CHECK(litryn_source_compact(f.source, request.expected_revision) == LITRYN_OK);
    litryn_authored_sidecar_destroy(f.sidecar);
    f.sidecar = NULL;
    litryn_authored_result_destroy(f.authored);
    f.authored = NULL;
    litryn_syntax_tree_destroy(f.syntax);
    f.syntax = NULL;
    litryn_token_stream_destroy(f.tokens);
    f.tokens = NULL;
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "Hello\n\nWorld", 12));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    printf("paragraph-start owned plan: %zu allocation failures, detached payload and compaction "
           "PASS\n",
           attempts);
    return true;
}

static bool paragraph_start_work(void)
{
    const size_t owners[] = {0, 10, 1000};
    const size_t widths[] = {2, 1024};
    for (size_t n = 0; n < COUNT(owners); ++n)
    {
        for (size_t w = 0; w < COUNT(widths); ++w)
        {
            size_t length = owners[n] * 7 + 5 + widths[w];
            char *source = NULL;
            CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) ==
                  LITRYN_OK);
            for (size_t i = 0; i < owners[n]; ++i)
            {
                memcpy(source + i * 7, "Tail.\n\n", 7);
            }
            memcpy(source + owners[n] * 7, "Hello", 5);
            memset(source + owners[n] * 7 + 5, '\n', widths[w]);
            fixture f;
            CHECK(build_fixture(&f, source, length));
            litryn_authored_result *full = NULL;
            CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                             (litryn_source_id){SOURCE_ID}, &full) == LITRYN_OK);
            for (size_t flat = 0; flat < 2; ++flat)
            {
                litryn_authored_text_edit_request request = planner_request(
                    &f, LITRYN_AUTHORED_EDIT_PARAGRAPH_START, litryn_authored_handle_null(), length,
                    0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "X", 1);
                if (flat)
                {
                    request.result = full;
                }
                litryn_authored_content_scope scope;
                CHECK(test_root_scope(&request, &scope) == LITRYN_OK);
                request.content_scope = &scope;
                litryn_authored_paragraph_gap gap;
                litryn_authored_edit_capability capability;
                litryn_authored_edit_measurement discovery;
                litryn_authored_edit_measurement planning;
                CHECK(litryn_authored_paragraph_gap_query(&request, true, length, &gap, &capability,
                                                          &discovery) == LITRYN_OK &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      discovery.allocation_calls == 0 && gap.position == length);
                size_t height = 1;
                for (size_t count = owners[n] + 1; count > 1; count /= 2)
                {
                    ++height;
                }
                CHECK(discovery.authored_records_inspected <= 12 + height &&
                      discovery.context_bytes_inspected <= widths[w] + 2);
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                CHECK(litryn_authored_paragraph_position_plan_create(
                          litryn_allocator_system(), &request, false, &plan, &disposition,
                          &capability, &planning) == LITRYN_OK &&
                      disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(planning.allocation_calls == 3 && planning.emitted_insert_bytes == 1 &&
                      planning.authored_records_inspected <= 32 + 4 * height &&
                      planning.context_bytes_inspected <= 2 * widths[w] + 4);
                printf("paragraph-start storage=%s owners=%zu gap_bytes=%zu discovery_records=%zu "
                       "discovery_source=%zu plan_records=%zu plan_source=%zu plan_allocations=%zu "
                       "emitted=%zu\n",
                       flat ? "full" : "reusable", owners[n], widths[w],
                       discovery.authored_records_inspected, discovery.context_bytes_inspected,
                       planning.authored_records_inspected, planning.context_bytes_inspected,
                       planning.allocation_calls, planning.emitted_insert_bytes);
                litryn_authored_text_edit_plan_destroy(plan);
            }
            litryn_authored_result_destroy(full);
            destroy_fixture(&f);
            litryn_deallocate(litryn_allocator_system(), source, length, 1);
        }
    }
    return true;
}
