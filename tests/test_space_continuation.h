#ifndef LITRYN_TEST_SPACE_CONTINUATION_H
#define LITRYN_TEST_SPACE_CONTINUATION_H

#include "test_space_cases.h"

static bool space_continuation_plans(void)
{
    for (size_t body = 0; body < 2; ++body)
        for (size_t i = 0; i < COUNT(continued_spaces); ++i)
        {
            fixture f;
            char before[CAPACITY];
            char after[CAPACITY];
            const size_t base = body ? 11 : 0;
            const size_t n =
                wrap((bytes){continued_spaces[i].before, strlen(continued_spaces[i].before)},
                     body != 0, before);
            const size_t m =
                wrap((bytes){continued_spaces[i].after, strlen(continued_spaces[i].after)},
                     body != 0, after);
            CHECK(build_fixture(&f, before, n));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, base + continued_spaces[i].position - 1, &text));
            /* Feed the writer the displayed spaces replaced along with the word.
             * The session exercises the same rows from their single marked stop. */
            char input[48];
            const size_t spaces = continued_spaces[i].removed / 8;
            const size_t characters = strlen(continued_spaces[i].payload);
            CHECK(spaces + characters <= sizeof(input) &&
                  continued_spaces[i].start + continued_spaces[i].removed ==
                      continued_spaces[i].position);
            memset(input, ' ', spaces);
            memcpy(input + spaces, continued_spaces[i].payload, characters);
            text_probe request =
                insertion(&f, text, base + continued_spaces[i].start, input, spaces + characters);
            request.to = base + continued_spaces[i].position;
            request.space_before = spaces == 0;
            litryn_general_edit *plan = NULL;

            CHECK(expect_plan(
                &request, base + continued_spaces[i].start, continued_spaces[i].removed,
                (bytes){continued_spaces[i].insert, strlen(continued_spaces[i].insert)},
                base + continued_spaces[i].post, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, after, m, NULL));
            if (continued_spaces[i].removed != 0)
            {
                CHECK(find_text_at(&f, base + continued_spaces[i].start, &text));
                size_t count;
                CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) ==
                      LITRYN_OK);
                bool raw = false;
                for (size_t j = 0; j < count; ++j)
                {
                    litryn_authored_text_fragment atom;
                    CHECK(litryn_authored_result_text_fragment(f.authored, text, j, &atom) ==
                          LITRYN_OK);
                    if (atom.origin.start <= base + continued_spaces[i].start &&
                        base + continued_spaces[i].start < atom.origin.start + atom.origin.length)
                        raw = atom.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                              !atom.has_secondary_origin;
                }
                CHECK(raw);
            }
            litryn_general_edit_destroy(plan);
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
            const size_t n = wrap((bytes)B("test\\spaXce()"), body != 0, before);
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
            text_probe request = insertion(&f, text, base + 4, " t", 2);
            request.to = base + 12;
            litryn_general_edit *plan = NULL;
            CHECK(expect_plan(&request, base + 4, 8, (bytes)B(" t"), base + 6,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            CHECK(apply_owned_plan(&f, plan, after, m, NULL));
            litryn_general_edit_destroy(plan);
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
        size_t allocations = 0;
        size_t held = 0;
        for (size_t k = 0; k < COUNT(owners); ++k)
        {
            const size_t length = width + 8 + owners[k] * 6;
            char *input = malloc(length + 1);
            CHECK(input != NULL);
            memset(input, 'a', width);
            memcpy(input + width, "\\space()", 8);
            for (size_t i = 0; i < owners[k]; ++i)
                memcpy(input + width + 8 + i * 6, "\n\nTail", 6);
            input[length] = 0;
            fixture f;
            CHECK(build_fixture(&f, input, length));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 0, &text));
            text_probe request = insertion(&f, text, width, " t", 2);
            request.to = width + 8;
            litryn_general_edit *plan = NULL;
            litryn_authored_edit_measurement work;
            test_allocator_state counted = {0};
            CHECK(probe_plan(test_allocator_make(&counted), &request, &plan, &work) == LITRYN_OK &&
                  plan);
            const litryn_source_edit *edits;
            size_t count;
            CHECK(litryn_general_edit_batch(plan, f.source, &edits, &count) == LITRYN_OK &&
                  count == 1 && edits->start == width && edits->delete_length == 8 &&
                  edits->insert_length == 2 && !memcmp(edits->insert, " t", 2));
            if (!k)
            {
                baseline = work;
                allocations = counted.attempts;
                held = counted.live_bytes;
            }
            CHECK(work.source_bytes_copied == baseline.source_bytes_copied &&
                  work.context_bytes_inspected == baseline.context_bytes_inspected &&
                  work.text_fragments_inspected == baseline.text_fragments_inspected &&
                  counted.attempts == allocations && counted.live_bytes == held);
            printf("space work width=%zu owners=%zu copied=%zu inspected=%zu fragments=%zu "
                   "allocations=%zu bytes=%zu syntax=%zu authored=%zu\n",
                   width, owners[k], work.source_bytes_copied, work.context_bytes_inspected,
                   work.text_fragments_inspected, counted.attempts, counted.live_bytes,
                   work.syntax_records_inspected, work.authored_records_inspected);
            litryn_general_edit_destroy(plan);
            CHECK(allocator_balanced(&counted));
            destroy_fixture(&f);
            free(input);
        }
    }
    return true;
}

static bool space_continuation_failures(void)
{
    fixture f;
    CHECK(build_fixture(&f, "test\\space()", 12));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 4, &text));
    text_probe request = insertion(&f, text, 4, " t", 2);
    request.to = 12;
    text_probe invalid = request;
    invalid.owner.expected_revision++;
    litryn_general_edit *plan = (void *)(uintptr_t)1;
    CHECK(probe_plan(litryn_allocator_system(), &invalid, &plan, NULL) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          plan == (void *)(uintptr_t)1);
    litryn_source *other;
    CHECK(litryn_source_create(litryn_allocator_system(), "test\\space()", 12, &other) ==
          LITRYN_OK);
    invalid = request;
    invalid.owner.source_id.value++;
    CHECK(probe_plan(litryn_allocator_system(), &invalid, &plan, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          plan == (void *)(uintptr_t)1);
    invalid = request;
    invalid.owner.expected_length++;
    CHECK(probe_plan(litryn_allocator_system(), &invalid, &plan, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          plan == (void *)(uintptr_t)1);
    test_allocator_state successful = {0};
    CHECK(probe_plan(test_allocator_make(&successful), &request, &plan, NULL) == LITRYN_OK && plan);
    const size_t count = successful.attempts;
    litryn_general_edit_destroy(plan);
    CHECK(count && allocator_balanced(&successful));
    for (size_t i = 1; i <= count; ++i)
    {
        test_allocator_state state = {.fail_on_attempt = i};
        CHECK(probe_plan(test_allocator_make(&state), &request, &plan, NULL) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !plan && allocator_balanced(&state));
        CHECK(litryn_source_revision(f.source) == 1 && source_is(f.source, "test\\space()", 12));
        state.fail_on_attempt = 0;
        CHECK(probe_plan(test_allocator_make(&state), &request, &plan, NULL) == LITRYN_OK && plan);
        litryn_general_edit_destroy(plan);
        CHECK(allocator_balanced(&state));
    }
    CHECK(
        expect_plan(&request, 4, 8, (bytes)B(" t"), 6, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
    bool wrong_changed = false;
    CHECK(test_plan_apply(plan, other, &wrong_changed) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!wrong_changed && source_is(other, "test\\space()", 12));
    litryn_source_destroy(other);
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    bool changed;
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(source_is(f.source, "test t", 6));
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_general_edit_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}
#endif
