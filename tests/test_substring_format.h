#ifndef LITRYN_TEST_SUBSTRING_FORMAT_H
#define LITRYN_TEST_SUBSTRING_FORMAT_H

static bool substring_deep_plan_failures(void)
{
    char before[512] = "";
    char after[512] = "";
    for (size_t i = 0; i < 20; ++i)
    {
        strcat(before, "\\strong{");
        strcat(after, "\\strong{");
    }
    strcat(before, "Hello");
    strcat(after, "H");
    for (size_t i = 0; i < 20; ++i)
    {
        strcat(before, "}");
        strcat(after, "}");
    }
    strcat(after, "ell");
    for (size_t i = 0; i < 20; ++i)
        strcat(after, "\\strong{");
    strcat(after, "o");
    for (size_t i = 0; i < 20; ++i)
        strcat(after, "}");
    fixture f;
    CHECK(build_fixture(&f, before, strlen(before)));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 161, &text));
    const test_format_request request =
        inline_format_request(&f, text, 161, 3, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    /* Every allocation the format range and its plan make, failed in turn: the baseline's
     * attempts are the sweep's ordinals. */
    size_t attempts = 0;
    {
        failing_allocator state = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work = {0};
        CHECK(test_inline_format_plan_create_strong(failing_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability, &work) == LITRYN_OK);
        /* The range acquires the paragraph's projection and the twenty scopes' contexts. */
        CHECK(state.attempts == 68 && work.allocation_calls == state.attempts);
        attempts = state.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
    }
    for (size_t fail = 0; fail <= attempts; ++fail)
    {
        failing_allocator state = {.fail_on_attempt = fail};
        litryn_authored_text_edit_plan *plan = (void *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_authored_edit_measurement work = {.source_bytes_copied = 987};
        const litryn_authored_edit_measurement sentinel = work;
        litryn_result status = test_inline_format_plan_create_strong(
            failing_allocator_make(&state), &request, &plan, &disposition, &capability, &work);
        if (fail)
        {
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && plan == (void *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  memcmp(&work, &sentinel, sizeof(work)) == 0 && state.live_count == 0);
            state.fail_on_attempt = 0;
            CHECK(test_inline_format_plan_create_strong(failing_allocator_make(&state), &request,
                                                        &plan, &disposition, &capability,
                                                        &work) == LITRYN_OK);
        }
        CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && state.live_count == 1 &&
              work.allocation_calls == attempts);
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == 181 && post.length == 3);
        litryn_authored_text_edit_plan_destroy(plan);
        unsigned char actual[512];
        CHECK(state.live_count == 0 && !state.metadata_error &&
              litryn_source_length(f.source) == strlen(before) &&
              litryn_source_copy(f.source, 1, 0, strlen(before), actual) == LITRYN_OK &&
              memcmp(actual, before, strlen(before)) == 0);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);

    /* A selection starting at a wrapper's leading space, which its text shows only as a
     * separator, refuses. */
    CHECK(build_fixture(&f, "a \\strong{ b}", 13));
    CHECK(find_text_at(&f, 10, &text));
    const test_format_request bad =
        inline_format_request(&f, text, 10, 2, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &bad, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION &&
          litryn_source_revision(f.source) == 1);
    destroy_fixture(&f);
    /* A comment line inside the wrapper's text is kept where it is, on its own line, in the part
     * that stays strong (EDITING "Comment lines in text"). */
    CHECK(build_fixture(&f, "\\strong{hello\n-- comment\n}", 26));
    CHECK(find_text_at(&f, 8, &text));
    const test_format_request kept =
        inline_format_request(&f, text, 8, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &kept, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
    CHECK(apply_owned_plan(&f, plan, "hell\\strong{o\n-- comment\n}", 26, NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

/* Independent transactions and source selections; expectations are not produced
 * by the formatter or by an inverse operation. Included by the planner suite. */
static bool substring_format_plans(void)
{
    const struct
    {
        const char *before, *after;
        size_t start, length, post;
        litryn_authored_wrapper_kind kind;
        litryn_authored_edit_wrapper_state state;
        size_t left, left_removed;
        const char *left_insert;
        size_t right, right_removed;
        const char *right_insert;
    } cases[] = {
        {"\\strong{1}2. item", "12. item", 8, 1, 0, 0, 0, 0, 8, "", 9, 1, ""},
        {"Hello", "\\strong{Hell}o", 0, 4, 8, 0, 1, 0, 0, "\\strong{", 4, 0, "}"},
        {"Hello", "H\\emph{ell}o", 1, 3, 7, 1, 1, 1, 0, "\\emph{", 4, 0, "}"},
        {"Hello", "Hell\\strong{o}", 4, 1, 12, 0, 1, 4, 0, "\\strong{", 5, 0, "}"},
        {"\\strong{Hello}", "Hell\\strong{o}", 8, 4, 0, 0, 0, 0, 8, "", 12, 0, "\\strong{"},
        {"\\strong{Hello}", "\\strong{H}ello", 9, 4, 10, 0, 0, 9, 0, "}", 13, 1, ""},
        {"\\strong{Hello}", "Hello", 8, 5, 0, 0, 0, 0, 8, "", 13, 1, ""},
        {"\\emph{Hello}", "\\emph{H}ell\\emph{o}", 7, 3, 8, 1, 0, 7, 0, "}", 10, 0, "\\emph{"},
        {"\\strong{Hello}", "\\strong{H}ell\\strong{o}", 9, 3, 10, 0, 0, 9, 0, "}", 12, 0,
         "\\strong{"},
        {"\\strong{Litryn}", "\\strong{\\emph{Lit}ryn}", 8, 3, 14, 1, 1, 8, 0, "\\emph{", 11, 0,
         "}"},
        {"\\strong{\\emph{Lit}ryn}", "\\strong{Litryn}", 14, 3, 8, 1, 0, 8, 6, "", 17, 1, ""},
        {"\\emph{\\strong{Hello}}", "\\emph{\\strong{H}ell\\strong{o}}", 15, 3, 16, 0, 0, 15, 0,
         "}", 18, 0, "\\strong{"},
        {"\\strong{\\emph{Hello}}", "\\strong{\\emph{H}}\\emph{ell}\\strong{\\emph{o}}", 15, 3, 23,
         0, 0, 15, 0, "}}\\emph{", 18, 0, "}\\strong{\\emph{"},
        {"\\strong{A\\emph{Hello}B}", "\\strong{A\\emph{H}}\\emph{ell}\\strong{\\emph{o}B}", 16, 3,
         24, 0, 0, 16, 0, "}}\\emph{", 19, 0, "}\\strong{\\emph{"},
        {"\\strong{\\strong{Hello}}", "\\strong{\\strong{H}}ell\\strong{\\strong{o}}", 17, 3, 19, 0,
         0, 17, 0, "}}", 20, 0, "\\strong{\\strong{"},
        {"Hello world", "Hel\\strong{lo wo}rld", 3, 5, 11, 0, 1, 3, 0, "\\strong{", 8, 0, "}"},
        {"a b", "a\\emph{ }b", 1, 1, 7, 1, 1, 1, 0, "\\emph{", 2, 0, "}"},
        {"a\\space{}b", "a\\strong{\\space{}}b", 1, 8, 9, 0, 1, 1, 0, "\\strong{", 9, 0, "}"},
        {"a\\*b", "a\\strong{\\*}b", 1, 2, 9, 0, 1, 1, 0, "\\strong{", 3, 0, "}"},
        {"a\\space{}b\\*c", "a\\emph{\\space{}b\\*}c", 1, 11, 7, 1, 1, 1, 0, "\\emph{", 12, 0, "}"},
        {"a\r\n  b", "a\\strong{\r\n  }b", 1, 4, 9, 0, 1, 1, 0, "\\strong{", 5, 0, "}"},
        {"Hello\\newline{}Tail", "\\strong{Hell}o\\newline{}Tail", 0, 4, 8, 0, 1, 0, 0, "\\strong{",
         4, 0, "}"},
    };

    const char *display[] = {"12. item", "Hello",   "Hello", "Hello",       "Hello",  "Hello",
                             "Hello",    "Hello",   "Hello", "Litryn",      "Litryn", "Hello",
                             "Hello",    "AHelloB", "Hello", "Hello world", "a b",    "a b",
                             "a*b",      "a b*c",   "a b",   "Hello\nTail"};
    const char *marks[] = {"00000000", "11110",   "02220", "00001",       "00001",  "10000",
                           "00000",    "20002",   "10001", "333111",      "111111", "32223",
                           "32223",    "1322231", "10001", "00011111000", "020",    "010",
                           "010",      "02220",   "010",   "1111000000"};
    CHECK(COUNT(display) == COUNT(cases) && COUNT(marks) == COUNT(cases));
    for (size_t row = 0; row < COUNT(cases); ++row)
        for (size_t body = 0; body < 2; ++body)
        {
            char before[512];
            char after[512];
            const size_t base = body ? strlen("\\document\n\n") : 0;
            snprintf(before, sizeof(before), body ? "\\document\n\n%s" : "%s", cases[row].before);
            snprintf(after, sizeof(after), body ? "\\document\n\n%s" : "%s", cases[row].after);
            fixture f;
            CHECK(build_fixture(&f, before, strlen(before)));
            const bool fragmented = row == 3 || row == 13 || row == 19;
            if (fragmented)
            {
                litryn_authored_sidecar_destroy(f.sidecar);
                f.sidecar = NULL;
                litryn_authored_result_destroy(f.authored);
                f.authored = NULL;
                for (size_t i = 0; i < strlen(before); ++i)
                {
                    const unsigned char temporary = (unsigned char)before[i] ^ 1u;
                    litryn_source_edit change = {i, 1, &temporary, 1};
                    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &change,
                                              1) == LITRYN_OK);
                    change.insert = before + i;
                    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &change,
                                              1) == LITRYN_OK);
                }
                CHECK(litryn_source_tree_piece_count(f.source) == strlen(before));
                CHECK(litryn_token_stream_lex(f.tokens, f.source,
                                              litryn_source_revision(f.source)) == LITRYN_OK);
                CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens,
                                               litryn_source_revision(f.source)) == LITRYN_OK);
                CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source,
                                                        f.syntax, (litryn_source_id){SOURCE_ID},
                                                        &f.authored, &f.sidecar,
                                                        NULL) == LITRYN_OK);
            }
            const litryn_u64 revision = litryn_source_revision(f.source);
            litryn_authored_handle text;
            CHECK(find_text_at(&f, base + cases[row].start, &text));
            test_format_request request = inline_format_request(
                &f, text, base + cases[row].start, cases[row].length, cases[row].state);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_authored_edit_measurement work;
            CHECK(test_inline_format_plan_create(litryn_allocator_system(), cases[row].kind,
                                                 &request, &plan, &disposition, &capability,
                                                 &work) == LITRYN_OK);
            if (disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                fprintf(stderr, "substring row %zu body %zu cap %d\n", row, body, (int)capability);
            CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE);
            CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 2);
            litryn_source_edit left;
            litryn_source_edit right;
            CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &left) == LITRYN_OK);
            CHECK(litryn_authored_text_edit_plan_edit(plan, 1, &right) == LITRYN_OK);
            CHECK(left.start == base + cases[row].left &&
                  left.delete_length == cases[row].left_removed &&
                  left.insert_length == strlen(cases[row].left_insert) &&
                  (left.insert_length == 0 ||
                   memcmp(left.insert, cases[row].left_insert, left.insert_length) == 0));
            CHECK(right.start == base + cases[row].right &&
                  right.delete_length == cases[row].right_removed &&
                  right.insert_length == strlen(cases[row].right_insert) &&
                  (right.insert_length == 0 ||
                   memcmp(right.insert, cases[row].right_insert, right.insert_length) == 0));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
            CHECK(post.start == base + cases[row].post && post.length == cases[row].length &&
                  post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                  post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
            /* Each displayed fragment's marks, as an editor reads them from the profile. */
            unsigned char actual[512];
            size_t used = 0;
            size_t children = 1;
            for (size_t c = 0; c < children; ++c)
            {
                litryn_authored_profile_projection *projection = NULL;
                CHECK(test_profile_root_child(f.source, f.syntax, f.authored,
                                              (litryn_source_id){SOURCE_ID}, c, &children,
                                              &projection));
                if (!projection)
                {
                    break;
                }
                for (size_t e = 0; e < litryn_authored_profile_projection_event_count(projection);
                     ++e)
                {
                    litryn_authored_profile_event event;
                    litryn_authored_text_fragment fragment;
                    litryn_authored_profile_context context;
                    CHECK(litryn_authored_profile_projection_event(projection, e, &event) ==
                          LITRYN_OK);
                    if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
                    {
                        continue;
                    }
                    CHECK(litryn_authored_profile_projection_fragment(projection, e, &fragment) ==
                              LITRYN_OK &&
                          litryn_authored_profile_projection_context(projection, event.context,
                                                                     &context) == LITRYN_OK);
                    size_t n;
                    CHECK(test_profile_fragment_text(f.source, &event, &fragment, actual + used,
                                                     sizeof(actual) - used, &n));
                    const unsigned mask =
                        (context.effective_strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 1u
                                                                                             : 0u) |
                        (context.effective_emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE
                             ? 2u
                             : 0u);
                    CHECK(used + n <= strlen(marks[row]));
                    for (size_t j = 0; j < n; ++j)
                        CHECK(mask == (unsigned)(marks[row][used + j] - '0'));
                    CHECK(fragment.origin.start >= base &&
                          fragment.origin.start + fragment.origin.length <=
                              base + strlen(cases[row].after));
                    used += n;
                }
                litryn_authored_profile_projection_destroy(projection);
            }
            if (used != strlen(display[row]) || memcmp(actual, display[row], used) != 0)
                fprintf(stderr, "substring display row=%zu got=%.*s\n", row, (int)used, actual);
            CHECK(used == strlen(display[row]) && memcmp(actual, display[row], used) == 0);
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    printf("substring source plans: %zu cases in both bodies\n", COUNT(cases));
    return substring_deep_plan_failures();
}
#endif
