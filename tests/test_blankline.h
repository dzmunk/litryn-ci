/* Marker expansion uses the real planner, incremental pipeline and cold oracle. */
static bool blankline_view_oracle(const fixture *f)
{
    litryn_authored_result *full = NULL;
    litryn_editor_view *a = NULL;
    litryn_editor_view *b = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax,
                                     (litryn_source_id){SOURCE_ID}, &full) == LITRYN_OK);
    litryn_editor_view_request request = {f->source,
                                          f->syntax,
                                          f->authored,
                                          {SOURCE_ID},
                                          litryn_source_revision(f->source),
                                          litryn_source_length(f->source)};
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, &a) == LITRYN_OK);
    request.result = full;
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, &b) == LITRYN_OK);
    CHECK(editor_views_equal(a, b, f->authored, full, f->source, (litryn_source_id){SOURCE_ID}));
    litryn_editor_view_destroy(a);
    litryn_editor_view_destroy(b);
    litryn_authored_result_destroy(full);
    return true;
}

static bool blankline_plans(void)
{
    static const struct
    {
        const char *before, *payload, *encoded, *after;
        size_t start, marker_length, blocks;
    } cases[] = {
        {"\\blankline{}", "Hello", "Hello", "Hello", 0, 12, 1},
        {"  \\blankline{}   ", "Hello", "Hello", "  Hello   ", 2, 12, 1},
        {"First.\n\n\\blankline{}\n\nLast.", "New", "New", "First.\n\nNew\n\nLast.", 8, 12, 3},
        {"First.\r\n\r\n\\blankline{}\r\n\r\nLast.", "New", "New", "First.\r\n\r\nNew\r\n\r\nLast.",
         10, 12, 3},
        {"First.\r\r\\blankline{}\r\rLast.", "New", "New", "First.\r\rNew\r\rLast.", 8, 12, 3},
        {"\\blankline{}\\blankline{}", "New", "New\n\n", "New\n\n\\blankline{}", 0, 12, 2},
        {"\\blankline{}\\blankline{}", "New", "\n\nNew", "\\blankline{}\n\nNew", 12, 12, 2},
        {"\\blankline{}", " ", "\\space{}", "\\space{}", 0, 12, 1},
        {"\\blankline{}", "  ", "\\space{}\\space{}", "\\space{}\\space{}", 0, 12, 1},
        {"\\blankline{}", "\\space()", "\\\\space()", "\\\\space()", 0, 12, 1},
        {"\\blankline{}\n\nTail", "New", "New", "New\n\nTail", 0, 12, 2},
        {"Head\n\n\\blankline{}", "New", "New", "Head\n\nNew", 6, 12, 2},
        {"\\blankline", "New", "New", "New", 0, 10, 1},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
        for (size_t body = 0; body < 2; ++body)
            for (size_t storage = 0; storage < 3; ++storage)
            {
                char before[CAPACITY];
                char after[CAPACITY];
                const size_t base = body ? 11 : 0;
                const size_t length =
                    wrap((bytes){cases[i].before, strlen(cases[i].before)}, body != 0, before);
                const size_t after_length =
                    wrap((bytes){cases[i].after, strlen(cases[i].after)}, body != 0, after);
                fixture f;
                CHECK(boundary_fixture(&f, before, length, storage));
                CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
                litryn_authored_handle marker;
                CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_BLANKLINE, base + cases[i].start,
                                   cases[i].marker_length, &marker));
                litryn_authored_node_info info;
                CHECK(litryn_authored_result_node(f.authored, marker, &info) == LITRYN_OK);
                CHECK(info.child_count == 0 && info.entry_count == 0 && info.issue_count == 0);
                const litryn_authored_text_edit_request request = planner_request(
                    &f, LITRYN_AUTHORED_EDIT_BLANKLINE, marker, base + cases[i].start, 0,
                    LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                    cases[i].payload, strlen(cases[i].payload));
                litryn_authored_text_edit_plan *plan = NULL;
                CHECK(expect_plan(&request, base + cases[i].start, cases[i].marker_length,
                                  (bytes){cases[i].encoded, strlen(cases[i].encoded)},
                                  base + cases[i].start + strlen(cases[i].encoded) -
                                      (strcmp(cases[i].encoded, "New\n\n") == 0 ? 2u : 0u),
                                  LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
                const litryn_u64 revision = litryn_source_revision(f.source);
                CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
                CHECK(litryn_source_revision(f.source) == revision + 1);
                CHECK(blankline_view_oracle(&f));
                CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
                litryn_authored_handle active;
                CHECK(find_body(&f, &active));
                CHECK(litryn_authored_result_node(f.authored, active, &info) == LITRYN_OK &&
                      info.child_count == cases[i].blocks + body);
                litryn_authored_text_edit_plan_destroy(plan);
                destroy_fixture(&f);
            }

    static const struct
    {
        const char *source;
        size_t start, length;
    } refusals[] = {
        {"\\blankline(\n-- [keep]\n )", 0, 24},
        {"\\blankline{}\n\n{Content}", 0, 12},
    };

    for (size_t i = 0; i < COUNT(refusals); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, refusals[i].source, strlen(refusals[i].source)));
        litryn_authored_handle marker;
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_BLANKLINE, refusals[i].start,
                           refusals[i].length, &marker));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_BLANKLINE, marker, refusals[i].start, 0,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, " ", 1);
        CHECK(expect_unsupported(&request,
                                 /* Empty options make the first marker invalid source. */
                                 i == 0 ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE
                                        : LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        CHECK(litryn_source_revision(f.source) == 1 &&
              source_is(f.source, refusals[i].source, strlen(refusals[i].source)));
        destroy_fixture(&f);
    }
    return true;
}

static bool blankline_syntax(void)
{
    static const struct
    {
        const char *source;
        size_t markers, texts, blocks;
        bool diagnosed;
    } cases[] = {
        {"\\blankline{}", 1, 0, 1, false},
        {"\\blankline{}\\blankline{}", 2, 0, 2, false},
        {"\n\n\\blankline{}\n\n\n\\blankline{}\n", 2, 0, 2, false},
        {"First.\\blankline{}Last.", 1, 2, 3, false},
        {"\\blankline \t(\r\n )", 1, 1, 2, false},
        {"\\blankline(\n-- [kept]\n)", 1, 0, 1, true}, /* Empty options. */
        {"\\blankline", 1, 0, 1, false},
        {"\\blankline(3)", 1, 0, 1, true},
        {"\\blankline(count: 3)", 1, 0, 1, true},
        {"\\blankline(]", 1, 0, 1, true},
        {"\\blankline{kept}", 1, 1, 1, true},
        {"\\blankline{} {kept}", 1, 1, 2, false},
        {"\\strong{\\blankline{kept}}", 1, 1, 1, true},
        {"\\strong{\\blankline{}}", 1, 0, 1, false},
        {"\\namespace.blankline", 0, 0, 1, false},
        {"\\blanklines", 0, 0, 1, false},
        {"\\Blankline", 0, 0, 1, false},
        {"--[[ \\blankline{} ]]", 0, 0, 0, false},
        {"\\lua{print('\\blankline{}')}", 0, 0, 1, false},
        {"\\foo(\"\\\\blankline()\")", 0, 0, 1, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, cases[i].source, strlen(cases[i].source)));
        CHECK(oracle_equal(&f, cases[i].source, strlen(cases[i].source)));
        if (authored_core_count(f.authored, LITRYN_AUTHORED_CORE_BLANKLINE) != cases[i].markers)
            fprintf(stderr, "blankline syntax case=%zu source=%s\n", i, cases[i].source);
        CHECK(authored_core_count(f.authored, LITRYN_AUTHORED_CORE_BLANKLINE) == cases[i].markers);
        CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_TEXT) == cases[i].texts);
        CHECK((litryn_syntax_tree_diagnostic_count(f.syntax) != 0) == cases[i].diagnosed);
        if (cases[i].diagnosed && cases[i].texts == 1)
        {
            bool body_retained = false;
            for (size_t n = 0; n < litryn_authored_result_node_count(f.authored); ++n)
            {
                litryn_authored_handle handle = {(litryn_u32)n};
                litryn_authored_node_info info;
                CHECK(litryn_authored_result_node(f.authored, handle, &info) == LITRYN_OK);
                if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                    continue;
                litryn_authored_construct_info construct;
                CHECK(litryn_authored_result_construct(f.authored, handle, &construct) ==
                      LITRYN_OK);
                if (construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE)
                    continue;
                for (size_t e = 0; e < info.entry_count; ++e)
                {
                    litryn_authored_entry entry;
                    CHECK(litryn_authored_result_entry(f.authored, handle, e, &entry) == LITRYN_OK);
                    if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                    {
                        litryn_authored_handle paragraph;
                        litryn_authored_handle text;
                        CHECK(sole_child(f.authored, entry.target, LITRYN_AUTHORED_PARAGRAPH,
                                         &paragraph));
                        CHECK(sole_child(f.authored, paragraph, LITRYN_AUTHORED_TEXT, &text));
                        body_retained = true;
                    }
                }
            }
            CHECK(body_retained);
        }
        litryn_editor_view *view = NULL;
        const litryn_editor_view_request request = {f.source,    f.syntax, f.authored,
                                                    {SOURCE_ID}, 1,        strlen(cases[i].source)};
        CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, &view) == LITRYN_OK);
        CHECK(litryn_editor_view_block_count(view) == cases[i].blocks);
        if (i == 0)
        {
            for (size_t position = 0; position <= 12; ++position)
            {
                litryn_editor_caret_location_disposition disposition;
                litryn_editor_caret_location_reason reason;
                litryn_editor_visual_target target = {.index = SIZE_MAX};
                CHECK(litryn_editor_caret_locate_source(
                          litryn_allocator_system(), view, f.source, (litryn_source_id){SOURCE_ID},
                          1, 12,
                          (litryn_authored_edit_caret){
                              {SOURCE_ID}, 1, position, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                          &disposition, &reason, &target, NULL) == LITRYN_OK);
                if (position == 0)
                    CHECK(target.kind == LITRYN_EDITOR_VISUAL_EMPTY_BLOCK && target.index == 0);
                else
                    CHECK(target.index == SIZE_MAX);
            }
        }
        if (cases[i].diagnosed)
        {
            litryn_editor_view_block block;
            CHECK(litryn_editor_view_block_at(view, 0, &block) == LITRYN_OK);
            CHECK(block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED && !block.has_empty_insertion);
        }
        litryn_editor_view_destroy(view);
        destroy_fixture(&f);
    }
    return true;
}

static bool blankline_failures(void)
{
    fixture f;
    CHECK(boundary_fixture(&f, "\\blankline{}", 12, 1));
    litryn_authored_handle marker;
    CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_BLANKLINE, 0, 12, &marker));
    char payload[] = "Hello";
    litryn_authored_text_edit_request request = planner_request(
        &f, LITRYN_AUTHORED_EDIT_BLANKLINE, marker, 0, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, payload, 5);
    litryn_authored_text_edit_request wrong = request;
    wrong.selection.start = 1;
    CHECK(expect_unsupported(&wrong, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    wrong = request;
    wrong.selection.start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    CHECK(expect_unsupported(&wrong, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    wrong = request;
    wrong.replacement_length = 0;
    CHECK(expect_unsupported(&wrong, LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET));
    failing_allocator baseline = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&baseline), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    const size_t attempts = baseline.attempts;
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(allocator_balanced(&baseline));
    for (size_t i = 1; i <= attempts; ++i)
    {
        failing_allocator state = {.fail_on_attempt = i};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        disposition = LITRYN_AUTHORED_EDIT_NOOP;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability,
                                                    NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY && allocator_balanced(&state) &&
              litryn_source_revision(f.source) == 2);
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocator_balanced(&state));
    }
    CHECK(expect_plan(&request, 0, 12, (bytes)B("Hello"), 5, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    payload[0] = 'X';
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(source_is(f.source, "Hello", 5));
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    printf("blankline planner allocation sites=%zu; detached payload/compaction PASS\n", attempts);
    return true;
}
