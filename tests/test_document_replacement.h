#include "test_document_replacement_cases.h"

static size_t replacement_fixture_source(char *out, const char *text, size_t ending)
{
    size_t n = 0;
    for (size_t i = 0; text[i]; ++i)
    {
        if (text[i] == '\n')
        {
            out[n++] = ending == 0 ? '\n' : '\r';
            if (ending == 1)
                out[n++] = '\n';
        }
        else
            out[n++] = text[i];
    }
    out[n] = 0;
    return n;
}

static bool document_replacement_plans(void)
{
    for (size_t row = 0; row < COUNT(document_replacements); ++row)
        for (size_t body = 0; body < 2; ++body)
            for (size_t ending = 0; ending < 3; ++ending)
                for (size_t storage = 0; storage < 3; ++storage)
                {
                    const document_replacement_case c = document_replacements[row];
                    char prefix[512];
                    char removed[1024];
                    char suffix[512];
                    char before[4096];
                    char after[4096];
                    const size_t a = replacement_fixture_source(prefix, c.prefix, ending);
                    const size_t n = replacement_fixture_source(removed, c.removed, ending);
                    (void)replacement_fixture_source(suffix, c.suffix, ending);
                    snprintf(before, sizeof(before), "%s%s%s%s%s", body ? "\\document\n" : "",
                             prefix, removed, suffix, body ? "" : "");
                    snprintf(after, sizeof(after), "%s%s%s%s%s", body ? "\\document\n" : "", prefix,
                             c.inserted, suffix, body ? "" : "");
                    action_fixture f;
                    CHECK(fixture_build(&f, before, strlen(before)));
                    if (storage)
                    {
                        const litryn_source_edit add = {strlen(before) / 2, 0, "!", 1};
                        const litryn_source_edit remove = {strlen(before) / 2, 1, NULL, 0};
                        CHECK(litryn_source_apply(f.source, 1, &add, 1) == LITRYN_OK &&
                              litryn_source_apply(f.source, 2, &remove, 1) == LITRYN_OK);
                        litryn_editor_view_destroy(f.view);
                        f.view = NULL;
                        litryn_authored_sidecar_destroy(f.sidecar);
                        f.sidecar = NULL;
                        litryn_authored_result_destroy(f.authored);
                        f.authored = NULL;
                        CHECK(litryn_token_stream_lex(f.tokens, f.source, 3) == LITRYN_OK &&
                              litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) ==
                                  LITRYN_OK &&
                              litryn_authored_update_initialize(
                                  litryn_allocator_system(), f.source, f.syntax,
                                  (litryn_source_id){SOURCE_ID}, &f.authored, &f.sidecar,
                                  NULL) == LITRYN_OK &&
                              fixture_make_view(&f));
                        if (storage == 2)
                            CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
                    }
                    litryn_editor_range_action_request r =
                        deletion_range_request(&f, c.first, c.start, c.last, c.end);
                    r.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
                    r.as.replace_literal.bytes = c.input;
                    r.as.replace_literal.length = strlen(c.input);
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition d;
                    litryn_authored_edit_capability cap;
                    litryn_editor_selection_range range;
                    const litryn_result status = litryn_editor_range_action_plan_create(
                        litryn_allocator_system(), &r, &plan, &d, &cap, &range, NULL);
                    if (status != LITRYN_OK || d != LITRYN_AUTHORED_EDIT_PREPARED)
                        fprintf(stderr,
                                "document replacement row=%zu body=%zu ending=%zu storage=%zu "
                                "status=%d cap=%d\n",
                                row, body, ending, storage, status, cap);
                    CHECK(status == LITRYN_OK && plan && d == LITRYN_AUTHORED_EDIT_PREPARED &&
                          cap == LITRYN_AUTHORED_EDIT_CAPABLE);
                    const expected_edit expected = {a + body * 10, n, c.inserted,
                                                    strlen(c.inserted)};
                    CHECK(expect_edits(plan, &expected, 1));
                    litryn_authored_edit_post_selection post;
                    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                          post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT &&
                          post.start == a + body * 10 + c.post_offset && !post.length &&
                          post.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
                          post.end_affinity == post.start_affinity);
                    CHECK(apply_roundtrip(
                        &f, plan, after, strlen(after),
                        (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, c.run, c.offset},
                        NULL, NULL, NULL));
                    litryn_editor_view_run current;
                    CHECK(litryn_editor_view_run_at(f.view, c.run, &current) == LITRYN_OK);
                    const unsigned marks =
                        (current.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 1u : 0u) |
                        (current.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE ? 2u : 0u);
                    CHECK(marks == c.marks &&
                          litryn_editor_view_block_count(f.view) == (row == 12 ? 3u : 1u));
                    litryn_authored_text_edit_plan_destroy(plan);
                    fixture_destroy(&f);
                }
    return true;
}

static bool document_replacement_refusals(void)
{
    const struct
    {
        const char *source, *input;
        size_t first, start, last, end;
    } cases[] = {
        {"ab\n\n\\unknown{}\n\ncd", "X", 0, 1, 2, 1},
        {"ab\n\n\\format{middle}\n\ncd", "X", 0, 1, 2, 1},
        {"ab\n\n\\unknown{middle}\n\ncd", "X", 0, 1, 1, 1},
        {"ab\n\n-- [ comment ] \n\ncd", "X", 0, 1, 1, 1},
        {"ab\n\n\\tokens(key: hidden)\n\ncd", "X", 0, 1, 1, 1},
        {"ab\n\n\\strong(size: 2){middle}\n\ncd", "X", 0, 1, 2, 1},
        {"ab\n\na\\strong{}b\n\ncd", "X", 0, 1, 3, 1},
        {"ab\n\n\\blankline(-- [comment]\n)\n\ncd", "X", 0, 1, 1, 1},
        {"aX\n\nYb", "́", 0, 1, 1, 1},
        {"aX\n\ńb", "X", 0, 1, 1, 0},
        {"🇦X\n\nYb", "🇧", 0, 4, 1, 1},
        {"aX\n\nY🇧", "🇦", 0, 1, 1, 1},
        {"👩‍X\n\nYb", "💻", 0, 7, 1, 1},
        {"aX\n\nYb", "\xff", 0, 1, 1, 1},
        {"aX\n\nYb", "X\rY", 0, 1, 1, 1},
        {"aX\n\nYb", "", 0, 1, 1, 1},
        {"aéX\n\nYb", "X", 0, 2, 1, 1},
        {"aX\n\nYb\xff", "X", 0, 1, 1, 1},
        {"ab\n\n\\strong(size:){middle}\n\ncd", "X", 0, 1, 1, 1},
        {"a X\n\nYb", "\nZ", 0, 2, 1, 1},
        {"aX\n\nY b", "Z\n", 0, 1, 1, 1},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_range_action_request r = deletion_range_request(
            &f, cases[i].first, cases[i].start,
            i < 8 || i == 18 ? litryn_editor_view_run_count(f.view) - 1 : cases[i].last,
            cases[i].end);
        r.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
        r.as.replace_literal.bytes = cases[i].input;
        r.as.replace_literal.length = strlen(cases[i].input);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability cap;
        litryn_editor_selection_range range;
        const litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &r, &plan, &d, &cap, &range, NULL);
        if (status != LITRYN_OK || d != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            fprintf(stderr, "replacement refusal row=%zu status=%d disposition=%d cap=%d\n", i,
                    status, d, cap);
        CHECK(status == LITRYN_OK && !plan && d == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}

static bool document_replacement_lifetime(void)
{
    const char *before = "\\strong{a X}\r\n\r\nMiddle\r\n\r\n\\blankline{}\r\n\r\n\\emph{Y b}";
    const char *after = "\\strong{a X}\\emph{ b}";
    for (size_t detached = 0; detached < 2; ++detached)
    {
        action_fixture f;
        action_fixture frozen;
        CHECK(fixture_build(&f, before, strlen(before)) &&
              fixture_build(&frozen, before, strlen(before)));
        litryn_editor_range_action_request r = deletion_range_request(&f, 0, 2, 2, 1);
        r.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
        r.as.replace_literal.bytes = "X";
        r.as.replace_literal.length = 1;
        test_allocator_state allocation = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability cap;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement work;
        CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&allocation), &r, &plan,
                                                     &d, &cap, &range, &work) == LITRYN_OK &&
              plan);
        const expected_edit expected = {10, 39, "X}\\emph{", 8};
        CHECK(expect_edits(plan, &expected, 1));
        CHECK(work.authored_edit.document_old_owners == 4 &&
              work.authored_edit.document_new_owners == 1);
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

static bool document_replacement_whitespace_boundaries(void)
{
    for (size_t i = 0; i < COUNT(document_replacement_boundaries); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, document_replacement_boundaries[i].source,
                            strlen(document_replacement_boundaries[i].source)));
        litryn_editor_range_action_request request = deletion_range_request(
            &f, document_replacement_boundaries[i].first, document_replacement_boundaries[i].offset,
            document_replacement_boundaries[i].last, document_replacement_boundaries[i].end);
        request.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
        request.as.replace_literal.bytes = "X";
        request.as.replace_literal.length = 1;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK);
        CHECK(range.selection.start == document_replacement_boundaries[i].source_start &&
              range.selection.start + range.selection.length ==
                  document_replacement_boundaries[i].source_end &&
              range.selection.roles[0] == LITRYN_AUTHORED_SELECTION_TEXT &&
              range.selection.roles[1] == LITRYN_AUTHORED_SELECTION_TEXT &&
              range.endpoints[0].target.index == request.visual.start.index &&
              range.endpoints[0].target.display_byte_offset ==
                  request.visual.start.display_byte_offset);
        litryn_editor_view_run endpoint;
        litryn_editor_view_run owner;
        litryn_editor_view_run selected;
        CHECK(
            litryn_editor_view_run_at(f.view, range.endpoints[0].target.index, &endpoint) ==
                LITRYN_OK &&
            litryn_editor_view_run_at(f.view, document_replacement_boundaries[i].endpoint_owner_run,
                                      &owner) == LITRYN_OK &&
            litryn_editor_view_run_at(f.view, document_replacement_boundaries[i].selected_side_run,
                                      &selected) == LITRYN_OK &&
            litryn_authored_handle_equal(endpoint.text, owner.text));
        if (document_replacement_boundaries[i].after)
        {
            CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                  (selected.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE) ==
                      document_replacement_boundaries[i].strong);
            const expected_edit edit = {document_replacement_boundaries[i].edit_start,
                                        document_replacement_boundaries[i].removed,
                                        document_replacement_boundaries[i].insert,
                                        strlen(document_replacement_boundaries[i].insert)};
            CHECK(expect_edits(plan, &edit, 1));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT && post.length == 0 &&
                  post.start == document_replacement_boundaries[i].post &&
                  post.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
                  post.end_affinity == post.start_affinity);
            CHECK(apply_roundtrip(
                &f, plan, document_replacement_boundaries[i].after,
                strlen(document_replacement_boundaries[i].after),
                (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                              document_replacement_boundaries[i].post_run,
                                              document_replacement_boundaries[i].post_offset},
                NULL, NULL, NULL));
            litryn_editor_view_run result;
            CHECK(litryn_editor_view_run_at(f.view, document_replacement_boundaries[i].post_run,
                                            &result) == LITRYN_OK &&
                  (result.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE) ==
                      document_replacement_boundaries[i].strong);
        }
        else
            CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY &&
                  source_equals(&f, document_replacement_boundaries[i].source,
                                strlen(document_replacement_boundaries[i].source)));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}
