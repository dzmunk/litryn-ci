/* Real source-planner boundary contracts, including shapes outside visual profiles. */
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

static bool boundary_supported_view(const fixture *f, const char *expected, size_t marked)
{
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_editor_view *view = NULL;
    litryn_editor_view *full = NULL;
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, f->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, f->source, tokens, revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, f->source, syntax, (litryn_source_id){SOURCE_ID},
                                     &authored) == LITRYN_OK);
    bool equal;
    CHECK(litryn_authored_result_equal(f->authored, authored, &equal) == LITRYN_OK && equal);
    const litryn_editor_view_request current = {f->source,   f->syntax, f->authored,
                                                {SOURCE_ID}, revision,  length};
    const litryn_editor_view_request oracle = {f->source,   syntax,   authored,
                                               {SOURCE_ID}, revision, length};
    CHECK(litryn_editor_view_create(allocator, &current, &view) == LITRYN_OK);
    CHECK(litryn_editor_view_create(allocator, &oracle, &full) == LITRYN_OK);
    CHECK(editor_views_equal(view, full, f->authored, authored, f->source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(litryn_editor_view_block_count(view) == 1);
    litryn_editor_view_block block;
    CHECK(litryn_editor_view_block_at(view, 0, &block) == LITRYN_OK &&
          block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH);
    unsigned char display[64];
    size_t at = 0;
    for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
    {
        litryn_editor_view_run run;
        size_t copied;
        CHECK(litryn_editor_view_run_at(view, i, &run) == LITRYN_OK);
        CHECK(litryn_editor_view_copy_run_text(view, i, f->source, (litryn_source_id){SOURCE_ID},
                                               revision, length, display + at, sizeof(display) - at,
                                               &copied, NULL) == LITRYN_OK);
        const litryn_authored_profile_mark_value strong =
            (marked == 1 || marked == 3) && at == 3 ? LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                                    : LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED;
        const litryn_authored_profile_mark_value emphasis =
            marked == 2 && at == 3 ? LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                   : LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED;
        CHECK(run.strong.value == strong && run.emphasis.value == emphasis);
        at += copied;
    }
    CHECK(at == strlen(expected) && memcmp(display, expected, at) == 0);
    litryn_editor_view_destroy(full);
    litryn_editor_view_destroy(view);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    return true;
}

static bool generated_space_text_boundaries(void)
{
    static const struct
    {
        const char *source;
        size_t start, removed;
        const char *payload;
        bool after;
        const char *insert, *result; /* NULL means non-destructive refusal. */
        size_t caret, group_before, group_after;
    } cases[] = {
        {"a {b}", 1, 0, " ", false, "\\space{}", "a\\space{} {b}", 9, 2, 10},
        {"a {b}", 2, 0, " ", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 2, 0, "  ", true, NULL, NULL, 0, 2, 0},
        {"a {b}", 1, 0, "x  ", false, "x\\space{}\\space{}", "ax\\space{}\\space{} {b}", 18, 2, 19},
        {"a {b}", 0, 1, "x ", false, "x\\space{}", "x\\space{} {b}", 9, 2, 10},
        {"a X{b}", 2, 1, "  ", false, NULL, NULL, 0, 3, 0},
        {"a X{b}", 2, 1, "Y  ", false, NULL, NULL, 0, 3, 0},
        {"aX {b}", 1, 1, " ", false, "\\space{}", "a\\space{} {b}", 9, 3, 10},
        {"a X {b}", 2, 1, "", false, NULL, NULL, 0, 4, 0},
        {"a      {b}", 1, 0, " ", false, "\\space{}", "a\\space{}      {b}", 9, 7, 15},
        {"a      {b}", 7, 0, " ", true, NULL, NULL, 0, 7, 0},
        {"a \t \t {b}", 1, 0, " ", false, "\\space{}", "a\\space{} \t \t {b}", 9, 6, 14},
        {"a X{b}", 2, 1, "", false, "", "a {b}", 2, 3, 2},
        {"a {b}", 1, 0, " x", false, " x", "a x {b}", 3, 2, 4},
        {"a {b}", 2, 0, " x", true, "\\space{}x", "a \\space{}x{b}", 11, 2, 11},
        {"a b", 2, 0, " ", true, "\\space{}", "a \\space{}b", 10, SIZE_MAX, SIZE_MAX},
        {"a ", 2, 0, " ", true, "\\space{}", "a \\space{}", 10, SIZE_MAX, SIZE_MAX},
        {"a \\strong{b}", 2, 0, " ", true, "\\space{}", "a \\space{}\\strong{b}", 10, SIZE_MAX,
         SIZE_MAX},
        {"a \\emph{b}", 2, 0, " ", true, "\\space{}", "a \\space{}\\emph{b}", 10, SIZE_MAX,
         SIZE_MAX},
        {"a \\strong{b}", 2, 0, " ", true, "\\space{}", "a \\space{}\\strong{b}", 10, SIZE_MAX,
         SIZE_MAX},
        {"a \\{b\\}", 2, 0, " ", true, "\\space{}", "a \\space{}\\{b\\}", 10, SIZE_MAX, SIZE_MAX},
        {"a `{b}`", 2, 0, " ", true, "\\space{}", "a \\space{}`{b}`", 10, SIZE_MAX, SIZE_MAX},
        {"a $ {b} $", 2, 0, " ", true, "\\space{}", "a \\space{}$ {b} $", 10, SIZE_MAX, SIZE_MAX},
        {"a \\lua{print('{b}')}", 2, 0, " ", true, "\\space{}", "a \\space{}\\lua{print('{b}')}",
         10, SIZE_MAX, SIZE_MAX},
        {"a \\foo(\"{b}\")", 2, 0, " ", true, "\\space{}", "a \\space{}\\foo(\"{b}\")", 10,
         SIZE_MAX, SIZE_MAX},
        {"a \n{b}", 2, 0, " ", true, "\\space{}", "a \\space{}\n{b}", 10, 3, 11},
        {"a \r\n{b}", 2, 0, " ", true, "\\space{}", "a \\space{}\r\n{b}", 10, 4, 12},
        {"a \r{b}", 2, 0, " ", true, "\\space{}", "a \\space{}\r{b}", 10, 3, 11},
        {"a {b}", 2, 0, "\\space()", true, "\\\\space()", "a \\\\space(){b}", 11, 2, 11},
        {"a\n    {b}", 6, 0, " ", true, NULL, NULL, 0, 6, 0},
        {"a\r\n    {b}", 7, 0, " ", true, NULL, NULL, 0, 7, 0},
        {"a\r    {b}", 6, 0, " ", true, NULL, NULL, 0, 6, 0},
        {"a\n    {b}", 1, 0, " ", false, "\\space{}", "a\\space{}\n    {b}", 9, 6, 14},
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
                const litryn_authored_edit_affinity affinity =
                    cases[i].after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                   : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                const litryn_authored_text_edit_request request = planner_request(
                    &f, LITRYN_AUTHORED_EDIT_TEXT, text, base + cases[i].start, cases[i].removed,
                    affinity, cases[i].removed ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : affinity,
                    cases[i].payload, strlen(cases[i].payload));
                if (cases[i].result == NULL)
                {
                    CHECK(expect_unsupported(&request,
                                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
                    CHECK(litryn_source_revision(f.source) == revision &&
                          source_is(f.source, before, before_length));
                    CHECK(oracle_equal(&f, before, before_length));
                    CHECK(direct_content_sibling(&f, base + cases[i].group_before));
                }
                else
                {
                    litryn_authored_text_edit_plan *plan = NULL;
                    CHECK(expect_plan(&request, base + cases[i].start, cases[i].removed,
                                      (bytes){cases[i].insert, strlen(cases[i].insert)},
                                      base + cases[i].caret,
                                      *cases[i].payload ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                        : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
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
                    if (i >= 15 && i <= 20)
                    {
                        CHECK(boundary_supported_view(&f,
                                                      i == 16   ? "a  "
                                                      : i == 20 ? "a  {b}"
                                                                : "a  b",
                                                      i >= 17 && i <= 19 ? i - 16 : 0));
                    }
                    litryn_authored_text_edit_plan_destroy(plan);
                }
                destroy_fixture(&f);
            }
        }
    }
    return true;
}

static bool generated_space_join_boundaries(void)
{
    const char *sources[] = {"a \n\n{b}", "a \n\n {b}", "a\n\n {b}"};
    for (size_t i = 0; i < COUNT(sources); ++i)
    {
        for (size_t variant = 0; variant < 2; ++variant)
        {
            char source[CAPACITY];
            const size_t length =
                wrap((bytes){sources[i], strlen(sources[i])}, variant != 0, source);
            fixture f;
            litryn_authored_handle left;
            litryn_authored_handle right;
            CHECK(build_fixture(&f, source, length));
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
            CHECK(body_paragraph(&f, 0, &left) && body_paragraph(&f, 1, &right));
            for (size_t separator = 0; separator < 2; ++separator)
            {
                const litryn_authored_paragraph_join_request request =
                    join_request(&f, left, right, (litryn_authored_edit_join_separator)separator);
                litryn_authored_text_edit_plan *plan =
                    (litryn_authored_text_edit_plan *)(uintptr_t)1;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                CHECK(litryn_authored_paragraph_join_plan_create(litryn_allocator_system(),
                                                                 &request, &plan, &disposition,
                                                                 &capability, NULL) == LITRYN_OK);
                CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                      capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH);
                CHECK(litryn_source_revision(f.source) == 1 && source_is(f.source, source, length));
            }
            destroy_fixture(&f);
        }
    }
    const join_plan_case safe[] = {
        {.before = B("a \n\n b"),
         .after = B("a \\space{}b"),
         .inserted = B("\\space{}"),
         .right_index = 1,
         .edit_start = 2,
         .edit_length = 3,
         .caret = 2,
         .separator = LITRYN_AUTHORED_EDIT_JOIN_NONE,
         .after_tree = TREE(1, P(1), TF(3, L(0, 2), ES(2), L(10, 1)))},
        {.before = B("a \n\n b"),
         .after = B("a \\space{} b"),
         .inserted = B("\\space{}"),
         .right_index = 1,
         .edit_start = 2,
         .edit_length = 2,
         .caret = 10,
         .separator = LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE,
         .after_tree = TREE(1, P(1), TF(3, L(0, 2), ES(2), L(10, 2)))},
        {.before = B("a \n\n\\strong{b}"),
         .after = B("a \\space{}\\strong{b}"),
         .inserted = B("\\space{}"),
         .right_index = 1,
         .edit_start = 2,
         .edit_length = 2,
         .caret = 10,
         .separator = LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE,
         .after_tree = TREE(1, P(2), TF(2, L(0, 2), ES(2)), S(10, 10, 1), T(18, 1))},
    };
    for (size_t i = 0; i < COUNT(safe); ++i)
    {
        CHECK(run_join_plan_case(&safe[i]));
    }
    return true;
}

static bool generated_space_empty_boundaries(void)
{
    const char *before[] = {"\n", "\\document\n\n"};
    const char *after[] = {"x\\space{}\\space{}\n", "\\document\n\nx\\space{}\\space{}"};
    for (size_t i = 0; i < COUNT(before); ++i)
    {
        fixture f;
        litryn_authored_handle body;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, before[i], strlen(before[i])));
        CHECK(find_body(&f, &body));
        const size_t start = i ? 11 : 0;
        const litryn_authored_text_edit_request request = planner_request(
            &f, i ? LITRYN_AUTHORED_EDIT_PARAGRAPH_START : LITRYN_AUTHORED_EDIT_EMPTY_BODY, body,
            start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "x  ", 3);
        CHECK(expect_plan(&request, start, 0, (bytes)B("x\\space{}\\space{}"), start + 17,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, after[i], strlen(after[i]), NULL));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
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
        const litryn_authored_edit_affinity affinity =
            unsafe ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, unsafe ? 7 : 1, 0, affinity, affinity, payload, 1);
        failing_allocator baseline = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&baseline), &request,
                                                    &plan, &disposition, &capability,
                                                    &work) == LITRYN_OK);
        /* Safe: suffix 1+8 and the next byte, and the bytes beside the edit that the `\\-` and
         * comment checks read. Unsafe: refused before generating. */
        CHECK(work.generated_boundary_bytes_inspected == (unsafe ? 0u : 10u));
        CHECK(work.context_bytes_inspected == (unsafe ? 7u : 11u));
        CHECK(disposition ==
              (unsafe ? LITRYN_AUTHORED_EDIT_UNSUPPORTED : LITRYN_AUTHORED_EDIT_PREPARED));
        CHECK(capability == (unsafe ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY
                                    : LITRYN_AUTHORED_EDIT_CAPABLE));
        const size_t attempts = baseline.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocator_balanced(&baseline));
        for (size_t ordinal = 1; ordinal <= attempts; ++ordinal)
        {
            failing_allocator state = {.fail_on_attempt = ordinal};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            disposition = LITRYN_AUTHORED_EDIT_NOOP;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            work =
                (litryn_authored_edit_measurement){.generated_boundary_bytes_inspected = SIZE_MAX};
            CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&state), &request,
                                                        &plan, &disposition, &capability,
                                                        &work) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  work.generated_boundary_bytes_inspected == SIZE_MAX &&
                  allocator_balanced(&state));
            CHECK(litryn_source_revision(f.source) == 2 &&
                  source_is(f.source, source, strlen(source)));
            state.fail_on_attempt = 0;
            CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&state), &request,
                                                        &plan, &disposition, &capability,
                                                        NULL) == LITRYN_OK);
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(allocator_balanced(&state));
        }
        if (!unsafe)
        {
            CHECK(expect_plan(&request, 1, 0, (bytes)B("\\space{}"), 9,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            payload[0] = 'X';
            litryn_authored_sidecar_destroy(f.sidecar);
            litryn_authored_result_destroy(f.authored);
            litryn_syntax_tree_destroy(f.syntax);
            litryn_token_stream_destroy(f.tokens);
            CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK);
            bool changed = false;
            CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                  changed);
            CHECK(source_is(f.source, "a\\space{}      b", 16));
            litryn_authored_edit_caret caret;
            CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                  caret.position == 9 && caret.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            litryn_authored_text_edit_plan_destroy(plan);
            litryn_source_destroy(f.source);
        }
        else
        {
            CHECK(direct_content_sibling(&f, 7));
            litryn_authored_text_edit_request safe = request;
            safe.replacement = "X";
            CHECK(expect_plan(&safe, 7, 0, (bytes)B("X"), 8, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              &plan));
            CHECK(apply_owned_plan(&f, plan, "a      X{b}", 11, NULL));
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
            CHECK(direct_content_sibling(&f, 8));
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    }
    return true;
}

/* Generic empty replacement keeps both surviving logical spaces and its own
 * BEFORE_NEXT post contract. This is not the Unicode collapsed-deletion API. */
static bool shielded_replacement_typing_history(void)
{
    for (size_t storage = 0; storage < 3; ++storage)
    {
        fixture f;
        CHECK(boundary_fixture(&f, "aa www zz\n", 10, storage));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 3, &text));
        litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 3, 3, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_plan(&request, 3, 4, (bytes)B("\\space{}"), 3,
                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &plan));
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
        CHECK(apply_owned_plan(&f, plan, "aa \\space{}zz\n", 14, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        const tree_expect shielded = TREE(1, P(1), TF(3, L(0, 3), ES(3), L(11, 2)));
        CHECK(expected_tree(&f, &shielded, 0));
        CHECK(boundary_supported_view(&f, "aa  zz", 0));
        CHECK(post.start == 3 && post.length == 0 && post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT);
        CHECK(post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
              post.end_affinity == post.start_affinity);
        CHECK(post.revision == litryn_source_revision(f.source));
        CHECK(find_text_at(&f, post.start, &text));
        request = planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, post.start, post.length,
                                  post.start_affinity, post.end_affinity, "X", 1);
        CHECK(expect_plan(&request, 3, 0, (bytes)B("X"), 4, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                          &plan));
        CHECK(apply_owned_plan(&f, plan, "aa X\\space{}zz\n", 15, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        const tree_expect typed = TREE(1, P(1), TF(3, L(0, 4), ES(4), L(12, 2)));
        CHECK(expected_tree(&f, &typed, 0));
        CHECK(boundary_supported_view(&f, "aa X zz", 0));
        destroy_fixture(&f);
    }
    return true;
}

static bool generated_space_boundaries(void)
{
    CHECK(shielded_replacement_typing_history());
    CHECK(generated_space_text_boundaries());
    CHECK(generated_space_join_boundaries());
    CHECK(generated_space_empty_boundaries());
    CHECK(generated_space_boundary_failures());
    return true;
}
