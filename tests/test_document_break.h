#include "test_document_break_cases.h"

static bool document_break_plans(void)
{
    for (size_t row = 0; row < COUNT(document_breaks); ++row)
        for (size_t body = 0; body < 2; ++body)
            for (size_t ending = 0; ending < 3; ++ending)
            {
                const document_break_case c = document_breaks[row];
                char before[2048];
                char after[2048];
                char inserted[512];
                char removed[1024];
                /* Old and requested separator spellings deliberately differ. */
                const size_t removed_length =
                    replacement_fixture_source(removed, c.removed, (ending + 1) % 3);
                const size_t emitted = replacement_fixture_source(inserted, c.inserted, ending);
                snprintf(before, sizeof(before), "%s%s%s%s%s", body ? "\\document\n" : "", c.prefix,
                         removed, c.suffix, body ? "" : "");
                snprintf(after, sizeof(after), "%s%s%s%s%s", body ? "\\document\n" : "", c.prefix,
                         inserted, c.suffix, body ? "" : "");
                action_fixture f;
                CHECK(fixture_build(&f, before, strlen(before)));
                if (ending == 2)
                {
                    const size_t split = strlen(before) / 2;
                    const litryn_source_edit add = {split, 0, "!", 1};
                    const litryn_source_edit remove = {split, 1, NULL, 0};
                    CHECK(litryn_source_apply(f.source, 1, &add, 1) == LITRYN_OK &&
                          litryn_source_apply(f.source, 2, &remove, 1) == LITRYN_OK);
                    litryn_editor_view_destroy(f.view);
                    f.view = NULL;
                    litryn_authored_sidecar_destroy(f.sidecar);
                    f.sidecar = NULL;
                    litryn_authored_result_destroy(f.authored);
                    f.authored = NULL;
                    CHECK(litryn_token_stream_lex(f.tokens, f.source, 3) == LITRYN_OK &&
                          litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) == LITRYN_OK &&
                          litryn_authored_update_initialize(litryn_allocator_system(), f.source,
                                                            f.syntax, (litryn_source_id){SOURCE_ID},
                                                            &f.authored, &f.sidecar,
                                                            NULL) == LITRYN_OK &&
                          fixture_make_view(&f));
                }
                const uint64_t revision = litryn_source_revision(f.source);
                litryn_editor_range_action_request request =
                    deletion_range_request(&f, c.first, c.start, c.last, c.end);
                request.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
                request.as.paragraph_break = (litryn_authored_edit_line_ending)ending;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                test_allocator_state allocation = {0};
                litryn_result status = litryn_editor_range_action_plan_create(
                    test_allocator_make(&allocation), &request, &plan, &disposition, &capability,
                    &range, &work);
                if (status != LITRYN_OK || !plan)
                    fprintf(stderr, "document break row=%zu body=%zu ending=%zu status=%d cap=%d\n",
                            row, body, ending, status, capability);
                CHECK(status == LITRYN_OK && plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE);
                const size_t attempts = allocation.attempts;
                const expected_edit edit = {body * 10 + strlen(c.prefix), removed_length, inserted,
                                            emitted};
                CHECK(expect_edits(plan, &edit, 1));
                litryn_authored_edit_post_selection post;
                litryn_authored_text_edit_plan_post_selection(plan, &post);
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                      post.start == edit.start + emitted && post.length == 0 &&
                      post.kind == (c.right_empty ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                                  : LITRYN_AUTHORED_EDIT_POST_TEXT) &&
                      post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      post.end_affinity == post.start_affinity);
                CHECK(work.authored_edit.document_new_owners == (c.right_empty ? 1u : 2u) &&
                      work.authored_edit.document_old_owners >= 2 &&
                      work.deletion.surviving.bytes_decoded == 0 &&
                      work.replacement_result.bytes_decoded == 0);
                litryn_authored_text_edit_plan_destroy(plan);
                CHECK(allocation.live_count == 0);
                if (!body && !ending)
                    for (size_t fail = 1; fail <= attempts; ++fail)
                    {
                        test_allocator_state state = {.fail_on_attempt = fail};
                        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
                        const litryn_editor_selection_range saved = range;
                        const litryn_editor_range_action_measurement saved_work = work;
                        CHECK(litryn_editor_range_action_plan_create(
                                  test_allocator_make(&state), &request, &plan, &disposition,
                                  &capability, &range, &work) == LITRYN_ERROR_OUT_OF_MEMORY &&
                              plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                              state.live_count == 0 && state.allocations == state.deallocations &&
                              memcmp(&saved, &range, sizeof(range)) == 0 &&
                              memcmp(&saved_work, &work, sizeof(work)) == 0 &&
                              source_equals(&f, before, strlen(before)));
                    }
                CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK &&
                      plan);
                /* The action has already destroyed its range and projections. */
                if (body && ending == 2)
                {
                    litryn_source *source = f.source;
                    f.source = NULL;
                    fixture_destroy(&f);
                    bool changed;
                    CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) ==
                              LITRYN_OK &&
                          changed);
                    char bytes[2048];
                    CHECK(litryn_source_copy(source, revision + 1, 0, strlen(after), bytes) ==
                              LITRYN_OK &&
                          memcmp(bytes, after, strlen(after)) == 0);
                    CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) !=
                          LITRYN_OK);
                    litryn_source_destroy(source);
                }
                else
                {
                    const size_t run = c.left_empty ? 0u : row == 15 ? 2u : 1u;
                    CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                          (litryn_editor_visual_target){
                                              c.right_empty ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                                                            : LITRYN_EDITOR_VISUAL_RUN,
                                              c.right_empty ? post.start : run, 0},
                                          NULL, NULL, NULL));
                    if (!c.right_empty)
                    {
                        litryn_editor_view_run current;
                        CHECK(litryn_editor_view_run_at(f.view, run, &current) == LITRYN_OK);
                        const unsigned marks =
                            (current.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 1u : 0u) |
                            (current.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 2u : 0u);
                        CHECK(marks == c.right_marks);
                    }
                }
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }
    return true;
}

static bool document_break_lifetime(void)
{
    const char *before = "\\strong{a X}\r\n\r\nMiddle\r\n\r\n\\blankline{}\r\n\r\n\\emph{Y b}";
    const char *after = "\\strong{a\\space{}}\n\n\\emph{\\space{}b}";
    for (size_t detached = 0; detached < 2; ++detached)
    {
        action_fixture f;
        action_fixture frozen;
        CHECK(fixture_build(&f, before, strlen(before)) &&
              fixture_build(&frozen, before, strlen(before)));
        litryn_editor_range_action_request r = deletion_range_request(&f, 0, 2, 2, 1);
        r.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
        r.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
        test_allocator_state allocation = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability cap;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement work;
        CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&allocation), &r, &plan,
                                                     &d, &cap, &range, &work) == LITRYN_OK &&
              plan);
        const expected_edit expected[] = {
            {9, 1, "\\space{}", 8}, {10, 39, "}\n\n\\emph{", 9}, {49, 1, "\\space{}", 8}};
        CHECK(expect_edits(plan, expected, 3));
        CHECK(work.authored_edit.document_old_owners == 4 &&
              work.authored_edit.document_new_owners == 2);
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(!allocation.live_count);
        for (size_t fail = 1; fail <= allocation.attempts; ++fail)
        {
            test_allocator_state a = {.fail_on_attempt = fail};
            plan = (void *)(uintptr_t)1;
            d = LITRYN_AUTHORED_EDIT_NOOP;
            cap = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            litryn_editor_selection_range saved;
            litryn_editor_range_action_measurement saved_work;
            memset(&range, 0x24, sizeof(range));
            memcpy(&saved, &range, sizeof(range));
            memset(&work, 0x37, sizeof(work));
            memcpy(&saved_work, &work, sizeof(work));
            CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&a), &r, &plan, &d,
                                                         &cap, &range,
                                                         &work) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  plan == (void *)(uintptr_t)1 && d == LITRYN_AUTHORED_EDIT_NOOP &&
                  cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  !memcmp(&saved, &range, sizeof(range)) &&
                  !memcmp(&saved_work, &work, sizeof(work)) && !a.live_count && !a.metadata_error &&
                  source_equals(&f, before, strlen(before)));
        }
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &r, &plan, &d, &cap,
                                                     &range, &work) == LITRYN_OK &&
              plan);
        bool changed = true;
        CHECK(litryn_authored_text_edit_plan_apply(plan, frozen.source, &changed) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              changed);
        CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
        if (!detached)
            CHECK(immutable_transition(&f, &frozen, plan, after));
        else
        {
            litryn_editor_view_destroy(f.view);
            f.view = NULL;
            litryn_authored_result_destroy(f.authored);
            f.authored = NULL;
            litryn_authored_sidecar_destroy(f.sidecar);
            f.sidecar = NULL;
            litryn_syntax_tree_destroy(f.syntax);
            f.syntax = NULL;
            litryn_token_stream_destroy(f.tokens);
            f.tokens = NULL;
            CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                  changed && source_equals(&f, after, strlen(after)));
        }
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&frozen);
        fixture_destroy(&f);
    }
    return true;
}

static bool document_break_refusals(void)
{
    const struct
    {
        const char *source;
        size_t start, end;
    } cases[] = {
        {"ab\n\n\\unknown{}\n\ncd", 1, 1},
        {"ab\n\n\\format{middle}\n\ncd", 1, 1},
        {"ab\n\n\\unknown{middle}\n\ncd", 1, 1},
        {"ab\n\n-- [ comment ] \n\ncd", 1, 1},
        {"ab\n\n\\tokens(key: hidden)\n\ncd", 1, 1},
        {"ab\n\n\\strong(size: 2){middle}\n\ncd", 1, 1},
        {"ab\n\na\\strong{}b\n\ncd", 1, 1},
        {"ab\n\n\\blankline(-- [comment]\n)\n\ncd", 1, 1},
        {"ab\n\n\\strong(size:){middle}\n\ncd", 1, 1},
        {"ab\n\na\\newline{}b\n\ncd", 1, 1},
        {"a\\newline{}b\n\ncd", 1, 1},
        {"ab\n\nc\\newline{}d", 1, 0},
        {"aéX\n\nYb", 2, 1},
        {"a👩‍💻X\n\nYb", 5, 1},
        {"aX\n\nYéb", 1, 2},
        {"aX\n\nYb\xff", 1, 1},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_range_action_request request = deletion_range_request(
            &f, 0, cases[i].start, litryn_editor_view_run_count(f.view) - 1, cases[i].end);
        request.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
        request.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        const litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, NULL);
        if (status != LITRYN_OK || plan)
            fprintf(stderr, "document break refusal=%zu status=%d cap=%d\n", i, status, capability);
        CHECK(status == LITRYN_OK && !plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}
