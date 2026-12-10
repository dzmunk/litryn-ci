#ifndef LITRYN_TEST_SPACE_CONTINUATION_H
#define LITRYN_TEST_SPACE_CONTINUATION_H

static bool space_continuation_plans(void)
{
    const struct
    {
        const char *before, *payload, *after, *insert;
        size_t position, start, removed, post;
    } rows[] = {
        {"test\\space{}", "t", "test t", " t", 12, 4, 8, 6},
        {"\\strong{test\\space{}}", "t", "\\strong{test t}", " t", 20, 12, 8, 14},
        {"\\emph{test\\space{}}", "t", "\\emph{test t}", " t", 18, 10, 8, 12},
        {"\\strong{test\\space{}}", "t", "\\strong{test t}", " t", 20, 12, 8, 14},
        {"\\strong{\\emph{test\\space{}}}", "t", "\\strong{\\emph{test t}}", " t", 26, 18, 8, 20},
        {"a\\space{}b", "λ", "a λb", " λ", 9, 1, 8, 4},
        {"a\\space{}b", "\xcc\x81",
         "a \xcc\x81"
         "b",
         " \xcc\x81", 9, 1, 8, 4},
        {"😀\\space{}", "😀", "😀 😀", " 😀", 12, 4, 8, 9},
        {"test\\space{}", "\\space()", "test \\\\space()", " \\\\space()", 12, 4, 8, 14},
        {"test\\space{}", "*", "test *", " *", 12, 4, 8, 6},
        {"test\\space{}\\space{}", "t", "test \\space{}t", " \\space{}t", 20, 4, 16, 14},
        {"x\\space{}\\space{}\\space{}", "y", "x \\space{}\\space{}y", " \\space{}\\space{}y", 25,
         1, 24, 19},
        {"test\\space{}\\space{}", "t", "test\\space{}t\\space{}", "t", 12, 12, 0, 13},
        {"test \\space{}", "t", "test \\space{}t", "t", 13, 13, 0, 14},
        {"test\\space{} b", "t", "test\\space{}t b", "t", 12, 12, 0, 13},
        {"\\space{}", "t", "\\space{}t", "t", 8, 8, 0, 9},
        {"\\strong{\\space{}}tail", "t", "\\strong{\\space{}t}tail", "t", 16, 16, 0, 17},
        {"a\\newline{}\\space{}", "t", "a\\newline{}\\space{}t", "t", 19, 19, 0, 20},
        {"a\\space{}\\newline{}b", "t", "a\\space{}t\\newline{}b", "t", 9, 9, 0, 10},
        {"test\\space(\n-- [x]\n thin)", "t", "test\\space(\n-- [x]\n thin)t", "t", 25, 25, 0, 26},
        {"\\strong{test\\space{}}tail", "t", "\\strong{test t}tail", " t", 20, 12, 8, 14},
        {"\\strong{test\\space{}}\\emph{\\space{}}", "t",
         "\\strong{test\\space{}t}\\emph{\\space{}}", "t", 20, 20, 0, 21},
        {"\\strong{test\\space{}} tail", "t", "\\strong{test\\space{}t} tail", "t", 20, 20, 0, 21},
        {"1.\\space{}", "t", "1. t", " t", 10, 2, 8, 4},
        {"Hello.\\space{}", "W", "Hello. W", " W", 14, 6, 8, 8},
        {"test\\space{}", " t", "test\\space{}\\space{}t", "\\space{}t", 12, 12, 0, 21},
        {"test\\space{}", "t ", "test t\\space{}", " t\\space{}", 12, 4, 8, 14},
        {"test\\space{}", "t  t", "test t \\space{}t", " t \\space{}t", 12, 4, 8, 16},
        {"test\\space{}x\\space{}y", "t", "test tx\\space{}y", " t", 12, 4, 8, 6},
        {"test\\space{}\r\n  next", "t", "test\\space{}t\r\n  next", "t", 12, 12, 0, 13},
    };

    for (size_t body = 0; body < 2; ++body)
        for (size_t i = 0; i < COUNT(rows); ++i)
        {
            fixture f;
            char before[CAPACITY];
            char after[CAPACITY];
            const size_t base = body ? 11 : 0;
            const size_t n =
                wrap((bytes){rows[i].before, strlen(rows[i].before)}, body != 0, before);
            const size_t m = wrap((bytes){rows[i].after, strlen(rows[i].after)}, body != 0, after);
            CHECK(build_fixture(&f, before, n));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, base + rows[i].position - 1, &text));
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, base + rows[i].position, 0,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                rows[i].payload, strlen(rows[i].payload));
            litryn_authored_text_edit_plan *plan = NULL;
            printf("space planner body=%zu row=%zu\n", body, i);
            CHECK(expect_plan(&request, base + rows[i].start, rows[i].removed,
                              (bytes){rows[i].insert, strlen(rows[i].insert)}, base + rows[i].post,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, after, m, NULL));
            if (rows[i].removed != 0)
            {
                litryn_text_transition transition;
                bool literal = true;
                CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
                CHECK(litryn_authored_text_edit_plan_literal_proof(
                          plan, request.result, f.source, &transition, &literal) == LITRYN_OK &&
                      !literal);
                CHECK(find_text_at(&f, base + rows[i].start, &text));
                size_t count;
                CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) ==
                      LITRYN_OK);
                bool raw = false;
                for (size_t j = 0; j < count; ++j)
                {
                    litryn_authored_text_fragment atom;
                    CHECK(litryn_authored_result_text_fragment(f.authored, text, j, &atom) ==
                          LITRYN_OK);
                    if (atom.origin.start <= base + rows[i].start &&
                        base + rows[i].start < atom.origin.start + atom.origin.length)
                        raw = atom.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                              !atom.has_secondary_origin;
                }
                CHECK(raw);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    return true;
}

static bool space_continuation_fragmented(void)
{
    for (size_t body = 0; body < 2; ++body)
        for (size_t compact = 0; compact < 2; ++compact)
        {
            fixture f = {0};
            char before[CAPACITY];
            char after[CAPACITY];
            const size_t n = wrap((bytes)B("test\\spaXce{}"), body != 0, before);
            const size_t m = wrap((bytes)B("test t"), body != 0, after);
            const size_t base = body ? 11 : 0;
            const litryn_allocator allocator = litryn_allocator_system();
            CHECK(litryn_source_create(allocator, before, n, &f.source) == LITRYN_OK);
            const litryn_source_edit fragmenting = {base + 8, 1, NULL, 0};
            CHECK(litryn_source_apply(f.source, 1, &fragmenting, 1) == LITRYN_OK);
            CHECK(litryn_token_stream_create(allocator, &f.tokens) == LITRYN_OK);
            CHECK(litryn_syntax_tree_create(allocator, &f.syntax) == LITRYN_OK);
            CHECK(litryn_token_stream_lex(f.tokens, f.source, 2) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 2) == LITRYN_OK);
            CHECK(litryn_authored_update_initialize(allocator, f.source, f.syntax,
                                                    (litryn_source_id){SOURCE_ID}, &f.authored,
                                                    &f.sidecar, NULL) == LITRYN_OK);
            if (compact)
                CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK);
            litryn_authored_handle text;
            CHECK(find_text_at(&f, base + 4, &text));
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, base + 12, 0,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "t", 1);
            litryn_authored_text_edit_plan *plan = NULL;
            CHECK(expect_plan(&request, base + 4, 8, (bytes)B(" t"), base + 6,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            CHECK(apply_owned_plan(&f, plan, after, m, NULL));
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    return true;
}

static bool space_continuation_work(void)
{
    const size_t owners[] = {0, 100, 1000};
    for (size_t width = 32; width <= 1024; width *= 32)
    {
        litryn_authored_edit_measurement baseline = {0};
        for (size_t k = 0; k < COUNT(owners); ++k)
        {
            const size_t length = width + 8 + owners[k] * 6;
            char *input = malloc(length + 1);
            CHECK(input != NULL);
            memset(input, 'a', width);
            memcpy(input + width, "\\space{}", 8);
            for (size_t i = 0; i < owners[k]; ++i)
                memcpy(input + width + 8 + i * 6, "\n\nTail", 6);
            input[length] = 0;
            fixture f;
            CHECK(build_fixture(&f, input, length));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 0, &text));
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, width + 8, 0,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "t", 1);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_authored_edit_measurement work;
            CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &request, &plan,
                                                        &disposition, &capability,
                                                        &work) == LITRYN_OK);
            CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && work.allocation_calls == 4 &&
                  /* With the byte before the edit, read by the `\\-` and comment checks. */
                  work.source_bytes_copied == width + 10 && work.emitted_insert_bytes == 2);
            if (k == 0)
                baseline = work;
            CHECK(work.source_bytes_copied == baseline.source_bytes_copied &&
                  work.context_bytes_inspected == baseline.context_bytes_inspected &&
                  work.text_fragments_inspected == baseline.text_fragments_inspected &&
                  work.allocation_calls == baseline.allocation_calls &&
                  work.allocated_bytes == baseline.allocated_bytes);
            printf("space work width=%zu owners=%zu copied=%zu inspected=%zu fragments=%zu "
                   "allocations=%zu bytes=%zu payload=%zu syntax=%zu authored=%zu\n",
                   width, owners[k], work.source_bytes_copied, work.context_bytes_inspected,
                   work.text_fragments_inspected, work.allocation_calls, work.allocated_bytes,
                   work.emitted_insert_bytes, work.syntax_records_inspected,
                   work.authored_records_inspected);
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
            free(input);
        }
    }
    return true;
}

static bool space_continuation_failures(void)
{
    fixture f;
    CHECK(build_fixture(&f, "test\\space{}", 12));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 4, &text));
    litryn_authored_text_edit_request request = planner_request(
        &f, LITRYN_AUTHORED_EDIT_TEXT, text, 12, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "t", 1);
    litryn_authored_text_edit_request invalid = request;
    invalid.expected_revision++;
    litryn_authored_text_edit_plan *sentinel = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition unchanged = LITRYN_AUTHORED_EDIT_NOOP;
    litryn_authored_edit_capability reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &invalid, &sentinel,
                                                &unchanged, &reason,
                                                NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(sentinel == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
          unchanged == LITRYN_AUTHORED_EDIT_NOOP &&
          reason == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
    litryn_source *other;
    CHECK(litryn_source_create(litryn_allocator_system(), "test\\space{}", 12, &other) ==
          LITRYN_OK);
    invalid = request;
    invalid.source_id.value++;
    CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &invalid, &sentinel,
                                                &unchanged, &reason,
                                                NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(sentinel == (litryn_authored_text_edit_plan *)(uintptr_t)1);
    invalid = request;
    invalid.selection.start = 6;
    CHECK(expect_unsupported(&invalid, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    invalid = request;
    invalid.replacement = "\xff";
    CHECK(expect_unsupported(&invalid, LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT));
    failing_allocator successful = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&successful), &request,
                                                &plan, &disposition, &capability,
                                                &work) == LITRYN_OK);
    const size_t count = successful.attempts;
    printf("space planner allocations=%zu bytes=%zu copied=%zu inspected=%zu fragments=%zu "
           "payload=%zu\n",
           work.allocation_calls, work.allocated_bytes, work.source_bytes_copied,
           work.context_bytes_inspected, work.text_fragments_inspected, work.emitted_insert_bytes);
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(allocator_balanced(&successful));
    for (size_t i = 1; i <= count; ++i)
    {
        failing_allocator state = {.fail_on_attempt = i};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        disposition = LITRYN_AUTHORED_EDIT_NOOP;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        work.text_fragments_inspected = SIZE_MAX;
        CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability,
                                                    &work) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              work.text_fragments_inspected == SIZE_MAX && allocator_balanced(&state));
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_text_edit_plan_create(failing_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocator_balanced(&state));
    }
    CHECK(
        expect_plan(&request, 4, 8, (bytes)B(" t"), 6, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
    bool wrong_changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, other, &wrong_changed) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!wrong_changed && source_is(other, "test\\space{}", 12));
    litryn_source_destroy(other);
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(source_is(f.source, "test t", 6));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}
#endif
