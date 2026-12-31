/* Real source-planner boundary contracts, including shapes the page does not admit. */
static bool direct_content_sibling(const fixture *f, size_t start)
{
    litryn_authored_handle body;
    litryn_authored_node_info info;
    CHECK(find_body(f, &body));
    CHECK(litryn_authored_result_node(f->authored, body, &info) == LITRYN_OK);
    bool found = false;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle paragraph;
        litryn_authored_node_info paragraph_info;
        CHECK(litryn_authored_result_child(f->authored, body, i, &paragraph) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f->authored, paragraph, &paragraph_info) == LITRYN_OK);
        if (paragraph_info.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            continue;
        }
        for (size_t j = 0; j < paragraph_info.child_count; ++j)
        {
            litryn_authored_handle content;
            litryn_authored_handle inner;
            litryn_authored_handle text;
            litryn_authored_node_info child;
            CHECK(litryn_authored_result_child(f->authored, paragraph, j, &content) == LITRYN_OK);
            CHECK(litryn_authored_result_node(f->authored, content, &child) == LITRYN_OK);
            if (child.kind != LITRYN_AUTHORED_CONTENT)
            {
                continue;
            }
            CHECK(has_origin(f->authored, content, LITRYN_AUTHORED_ORIGIN_WHOLE, start, 3));
            CHECK(sole_child(f->authored, content, LITRYN_AUTHORED_PARAGRAPH, &inner));
            CHECK(sole_child(f->authored, inner, LITRYN_AUTHORED_TEXT, &text));
            CHECK(has_origin(f->authored, text, LITRYN_AUTHORED_ORIGIN_WHOLE, start + 1, 1));
            found = true;
        }
    }
    CHECK(found);
    /* Independently verify CST direct ownership, not merely a retained descendant. */
    found = false;
    for (size_t i = 0; i < litryn_syntax_tree_node_count(f->syntax); ++i)
    {
        litryn_syntax_node_info parent;
        CHECK(litryn_syntax_tree_node(f->syntax, i, &parent) == LITRYN_OK);
        if (parent.kind != LITRYN_SYNTAX_PARAGRAPH)
        {
            continue;
        }
        size_t child;
        CHECK(litryn_syntax_tree_first_child(f->syntax, i, &child) == LITRYN_OK);
        while (child != LITRYN_SYNTAX_NONE)
        {
            litryn_syntax_node_info node;
            CHECK(litryn_syntax_tree_node(f->syntax, child, &node) == LITRYN_OK);
            if (node.kind == LITRYN_SYNTAX_CONTENT && node.start == start && node.length == 3)
            {
                CHECK(node.flags == 0);
                found = true;
            }
            CHECK(litryn_syntax_tree_next_sibling(f->syntax, child, &child) == LITRYN_OK);
        }
    }
    CHECK(found);
    return true;
}

static bool boundary_fixture(fixture *f, const char *source, size_t length, size_t storage)
{
    if (storage == 0)
    {
        return build_fixture(f, source, length);
    }
    /* Remove interleaved sentinels before parsing: each actual byte lies in a
     * separate source piece. The request itself always uses the real planner. */
    char interleaved[CAPACITY];
    litryn_source_edit edits[CAPACITY / 2];
    CHECK(length < CAPACITY / 2);
    for (size_t i = 0; i < length; ++i)
    {
        interleaved[2 * i] = source[i];
        interleaved[2 * i + 1] = '~';
        edits[i] = (litryn_source_edit){2 * i + 1, 1, NULL, 0};
    }
    *f = (fixture){0};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, interleaved, 2 * length, &f->source) == LITRYN_OK);
    CHECK(litryn_source_apply(f->source, 1, edits, length) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f->source, f->syntax,
                                            (litryn_source_id){SOURCE_ID}, &f->authored,
                                            &f->sidecar, NULL) == LITRYN_OK);
    if (storage == 2)
    {
        CHECK(litryn_source_compact(f->source, 2) == LITRYN_OK);
        CHECK(litryn_source_revision(f->source) == 2);
    }
    return true;
}

static bool generated_space_text_boundaries(void)
{
    static const struct
    {
        const char *source;
        size_t start;
        const char *payload;
        bool after;
        const char *insert, *result; /* NULL means non-destructive refusal. */
        size_t caret, group_before, group_after;
    } cases[] = {
        {"a {b}", 1, " ", false, NULL, NULL, 0, 2, 0},
        {"a {b}", 2, " ", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 2, "  ", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 2, "\n", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 2, "_", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 2, "^", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 1, "x  ", false, NULL, NULL, 0, 2, 0},
        {"a      {b}", 1, " ", false, NULL, NULL, 0, 7, 0},
        {"a      {b}", 7, " ", true, NULL, NULL, 0, 7, 0},
        {"a \t \t {b}", 1, " ", false, NULL, NULL, 0, 6, 0},
        {"a {b}", 1, " x", false, " x", "a x {b}", 3, 2, 4},
        {"a {b}", 2, " x", true, "\\space()x", "a \\space()x{b}", 11, 2, 11},
        {"a b", 2, " ", true, "\\space()", "a \\space()b", 10, SIZE_MAX, SIZE_MAX},
        {"a ", 2, " ", true, "\\space", "a \\space", 8, SIZE_MAX, SIZE_MAX},
        {"a \\strong{b}", 2, " ", true, "\\space", "a \\space\\strong{b}", 8, SIZE_MAX, SIZE_MAX},
        {"a \\emph{b}", 2, " ", true, "\\space", "a \\space\\emph{b}", 8, SIZE_MAX, SIZE_MAX},
        {"a \\strong{b}", 2, " ", true, "\\space", "a \\space\\strong{b}", 8, SIZE_MAX, SIZE_MAX},
        {"a \\{b\\}", 2, " ", true, "\\space", "a \\space\\{b\\}", 8, SIZE_MAX, SIZE_MAX},
        {"a `{b}`", 2, " ", true, "\\space", "a \\space`{b}`", 8, SIZE_MAX, SIZE_MAX},
        {"a $ {b} $", 2, " ", true, "\\space", "a \\space$ {b} $", 8, SIZE_MAX, SIZE_MAX},
        {"a \\lua{print('{b}')}", 2, " ", true, "\\space", "a \\space\\lua{print('{b}')}", 8,
         SIZE_MAX, SIZE_MAX},
        {"a \\foo(\"{b}\")", 2, " ", true, "\\space", "a \\space\\foo(\"{b}\")", 8, SIZE_MAX,
         SIZE_MAX},
        {"a \n{b}", 2, " ", true, NULL, NULL, 0, 3, 0},
        {"a \r\n{b}", 2, " ", true, NULL, NULL, 0, 4, 0},
        {"a \r{b}", 2, " ", true, NULL, NULL, 0, 3, 0},
        {"a {b}", 2, "\\space()", true, "\\\\space()", "a \\\\space(){b}", 11, 2, 11},
        {"a\n    {b}", 6, " ", true, NULL, NULL, 0, 6, 0},
        {"a\r\n    {b}", 7, " ", true, NULL, NULL, 0, 7, 0},
        {"a\r    {b}", 6, " ", true, NULL, NULL, 0, 6, 0},
        {"a\n    {b}", 1, " ", false, NULL, NULL, 0, 6, 0},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t configured_root = 0; configured_root < 2; ++configured_root)
        {
            for (size_t storage = 0; storage < 3; ++storage)
            {
                char before[CAPACITY];
                char after[CAPACITY];
                const size_t base = configured_root ? 11 : 0;
                const size_t before_length = wrap((bytes){cases[i].source, strlen(cases[i].source)},
                                                  configured_root != 0, before);
                fixture f;
                CHECK(boundary_fixture(&f, before, before_length, storage));
                CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
                if (i < 2)
                {
                    const tree_expect original =
                        TREE(1, P(2), T(0, 2), {.kind = LITRYN_AUTHORED_CONTENT, .children = 1},
                             P(1), T(3, 1));
                    CHECK(expected_tree(&f, &original, base));
                }
                if (cases[i].group_before != SIZE_MAX)
                {
                    CHECK(direct_content_sibling(&f, base + cases[i].group_before));
                }
                litryn_authored_handle text;
                CHECK(find_text_at(&f, base, &text));
                const litryn_u64 revision = litryn_source_revision(f.source);
                CHECK(cases[i].after == (cases[i].source[cases[i].start - 1] == ' '));
                const text_probe request = insertion(&f, text, base + cases[i].start,
                                                     cases[i].payload, strlen(cases[i].payload));
                if (cases[i].result == NULL)
                {
                    CHECK(expect_refusal(&request));
                    CHECK(litryn_source_revision(f.source) == revision &&
                          source_is(f.source, before, before_length));
                    CHECK(oracle_equal(&f, before, before_length));
                    CHECK(direct_content_sibling(&f, base + cases[i].group_before));
                }
                else
                {
                    litryn_general_edit *plan = NULL;
                    CHECK(expect_plan(&request, base + cases[i].start, 0,
                                      (bytes){cases[i].insert, strlen(cases[i].insert)},
                                      base + cases[i].caret, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                      &plan));
                    const size_t after_length =
                        wrap((bytes){cases[i].result, strlen(cases[i].result)},
                             configured_root != 0, after);
                    CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
                    CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
                    if (cases[i].group_after != SIZE_MAX)
                    {
                        CHECK(direct_content_sibling(&f, base + cases[i].group_after));
                    }
                    if (!strncmp(cases[i].source + cases[i].start, "\\strong{", 8) ||
                        !strncmp(cases[i].source + cases[i].start, "\\emph{", 6))
                    {
                        CHECK(authored_kind_count(f.authored,
                                                  cases[i].source[cases[i].start + 1] == 'e'
                                                      ? LITRYN_AUTHORED_EMPHASIS
                                                      : LITRYN_AUTHORED_STRONG) == 1);
                    }
                    litryn_general_edit_destroy(plan);
                }
                destroy_fixture(&f);
            }
        }
    }
    return true;
}

static bool generated_space_boundary_failures(void)
{
    for (size_t unsafe = 0; unsafe < 2; ++unsafe)
    {
        fixture f;
        litryn_authored_handle text;
        const char *source = unsafe ? "a      {b}" : "a      b";
        CHECK(boundary_fixture(&f, source, strlen(source), 1));
        CHECK(find_text_at(&f, 0, &text));
        char payload[] = " ";
        const text_probe request = insertion(&f, text, unsafe ? 7 : 1, payload, 1);
        test_allocator_state baseline = {0};
        litryn_general_edit *plan = NULL;
        CHECK(probe_plan(test_allocator_make(&baseline), &request, &plan, NULL) == LITRYN_OK &&
              !!plan == !unsafe);
        const size_t attempts = baseline.attempts;
        litryn_general_edit_destroy(plan);
        CHECK(allocator_balanced(&baseline));
        for (size_t ordinal = 1; ordinal <= attempts; ++ordinal)
        {
            test_allocator_state state = {.fail_on_attempt = ordinal};
            plan = (litryn_general_edit *)(uintptr_t)1;
            CHECK(probe_plan(test_allocator_make(&state), &request, &plan, NULL) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  !plan && allocator_balanced(&state));
            CHECK(litryn_source_revision(f.source) == 2 &&
                  source_is(f.source, source, strlen(source)));
            state.fail_on_attempt = 0;
            CHECK(probe_plan(test_allocator_make(&state), &request, &plan, NULL) == LITRYN_OK &&
                  !!plan == !unsafe);
            litryn_general_edit_destroy(plan);
            CHECK(allocator_balanced(&state));
        }
        if (!unsafe)
        {
            CHECK(expect_plan(&request, 1, 0, (bytes)B("\\space"), 7,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            payload[0] = 'X';
            litryn_authored_sidecar_destroy(f.sidecar);
            litryn_authored_result_destroy(f.authored);
            litryn_syntax_tree_destroy(f.syntax);
            litryn_token_stream_destroy(f.tokens);
            CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK);
            bool changed = false;
            CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
            CHECK(source_is(f.source, "a\\space      b", 14));
            const litryn_authored_edit_post_selection caret = litryn_general_edit_post(plan);
            CHECK(caret.start == 7 && caret.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            litryn_general_edit_destroy(plan);
            litryn_source_destroy(f.source);
        }
        else
        {
            CHECK(direct_content_sibling(&f, 7));
            text_probe safe = request;
            safe.text = "X";
            CHECK(expect_plan(&safe, 7, 0, (bytes)B("X"), 8, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              &plan));
            CHECK(apply_owned_plan(&f, plan, "a      X{b}", 11, NULL));
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
            CHECK(direct_content_sibling(&f, 8));
            litryn_general_edit_destroy(plan);
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool generated_space_boundaries(void)
{
    CHECK(generated_space_text_boundaries());
    CHECK(generated_space_boundary_failures());
    return true;
}
