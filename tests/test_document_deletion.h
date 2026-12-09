#include "test_document_deletion_cases.h"

/* Exact source plans are an independent behavior specification, including
 * spelling and footprints. Canonical post-state equality alone cannot detect
 * a refactor which changes the original-coordinate transaction. */
static const struct
{
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    size_t count, footprint_start, footprint_length;
    expected_edit edits[3];
} document_deletion_plans_expected[] = {
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     7,
     16,
     {
         {7, 16, "", 0},
     }}, /* fixture 0 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     15,
     23,
     {
         {15, 23, "}\\emph{", 7},
     }}, /* fixture 1 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     3,
     34,
     {
         {3, 34, "", 0},
     }}, /* fixture 2 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     3,
     56,
     {
         {3, 56, "", 0},
     }}, /* fixture 3 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     1,
     30,
     {
         {1, 30, "", 0},
     }}, /* fixture 4 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     0,
     8,
     {
         {0, 8, "", 0},
     }}, /* fixture 5 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     1,
     11,
     {
         {1, 11, "", 0},
     }}, /* fixture 6 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     0,
     12,
     {
         {0, 12, "\\blankline{}", 12},
     }}, /* fixture 7 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     3,
     12,
     {
         {3, 12, "\\blankline{}", 12},
     }}, /* fixture 8 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     0,
     26,
     {
         {0, 26, "\\blankline{}", 12},
     }}, /* fixture 9 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     3,
     10,
     {
         {3, 10, "", 0},
     }}, /* fixture 10 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     0,
     26,
     {
         {0, 26, "\\blankline{}", 12},
     }}, /* fixture 11 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     0,
     3,
     {
         {0, 3, "\\blankline{}", 12},
     }}, /* fixture 12 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     19,
     7,
     {
         {19, 7, "\\blankline{}", 12},
     }}, /* fixture 13 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     1,
     4,
     {
         {1, 4, "", 0},
     }}, /* fixture 14 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     1,
     7,
     {
         {1, 7, "", 0},
     }}, /* fixture 15 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     2,
     2,
     5,
     {
         {2, 4, "", 0},
         {6, 1, "\\space{}", 8},
     }}, /* fixture 16 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     2,
     1,
     5,
     {
         {1, 1, "\\space{}", 8},
         {2, 4, "", 0},
     }}, /* fixture 17 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     2,
     0,
     5,
     {
         {0, 4, "", 0},
         {4, 1, "\\space{}", 8},
     }}, /* fixture 18 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     9,
     11,
     {
         {9, 11, "}\\emph{", 7},
     }}, /* fixture 19 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     9,
     4,
     {
         {9, 4, "", 0},
     }}, /* fixture 20 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     11,
     4,
     {
         {11, 4, "", 0},
     }}, /* fixture 21 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     1,
     4,
     {
         {1, 4, "", 0},
     }}, /* fixture 22 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     2,
     4,
     {
         {2, 4, "", 0},
     }}, /* fixture 23 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     17,
     20,
     {
         {17, 20, "}}\\strong{\\emph{", 16},
     }}, /* fixture 24 */
    {LITRYN_AUTHORED_EDIT_PREPARED,
     LITRYN_AUTHORED_EDIT_CAPABLE,
     1,
     8,
     4,
     {
         {8, 4, "", 0},
     }}, /* fixture 25 */
};

static bool document_deletion_plan_exact(size_t row, size_t offset,
                                         const litryn_authored_text_edit_plan *plan,
                                         litryn_authored_edit_disposition disposition,
                                         litryn_authored_edit_capability capability)
{
    CHECK(row < COUNT(document_deletion_plans_expected));
    CHECK(disposition == document_deletion_plans_expected[row].disposition &&
          capability == document_deletion_plans_expected[row].capability);
    const size_t count = document_deletion_plans_expected[row].count;
    CHECK(litryn_authored_text_edit_plan_edit_count(plan) == count);
    size_t start;
    size_t length;
    CHECK(litryn_authored_text_edit_plan_footprint(plan, &start, &length) == LITRYN_OK &&
          start == document_deletion_plans_expected[row].footprint_start + offset &&
          length == document_deletion_plans_expected[row].footprint_length);
    for (size_t i = 0; i < count; ++i)
    {
        const expected_edit expected = document_deletion_plans_expected[row].edits[i];
        litryn_source_edit edit;
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edit) == LITRYN_OK &&
              edit.start == expected.start + offset && edit.delete_length == expected.removed &&
              edit.insert_length == expected.inserted_length &&
              (!edit.insert_length || !memcmp(edit.insert, expected.inserted, edit.insert_length)));
    }
    return true;
}

static bool document_deletion_plans(void)
{
    CHECK(COUNT(document_deletion_plans_expected) == COUNT(document_deletions));
    for (size_t row = 0; row < COUNT(document_deletions); ++row)
        for (size_t body = 0; body < 2; ++body)
            for (size_t fragmented = 0; fragmented < 3; ++fragmented)
            {
                const document_deletion_case c = document_deletions[row];
                char before[1024];
                char after[1024];
                snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", c.before,
                         body ? "" : "");
                snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", c.after,
                         body ? "" : "");
                action_fixture f;
                CHECK(fixture_build(&f, before, strlen(before)));
                if (fragmented)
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
                          litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) == LITRYN_OK &&
                          litryn_authored_update_initialize(litryn_allocator_system(), f.source,
                                                            f.syntax, (litryn_source_id){SOURCE_ID},
                                                            &f.authored, &f.sidecar,
                                                            NULL) == LITRYN_OK &&
                          fixture_make_view(&f));
                    if (fragmented == 2)
                        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
                }
                litryn_editor_range_action_request r =
                    deletion_range_request(&f, c.first, c.start, c.last, c.end);
                if (c.structural)
                    r.visual.start.kind = r.visual.end.kind = LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                litryn_result status = litryn_editor_range_action_plan_create(
                    litryn_allocator_system(), &r, &plan, &disposition, &capability, &range, &work);
                if (status != LITRYN_OK || disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                    fprintf(stderr, "document deletion row=%zu body=%zu status=%d capability=%d\n",
                            row, body, status, capability);
                CHECK(status == LITRYN_OK && plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(document_deletion_plan_exact(row, body * 10, plan, disposition, capability));
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
                if (post.start != c.post + body * 10)
                    fprintf(stderr, "post row=%zu got=%zu expected=%zu\n", row, post.start,
                            c.post + body * 10);
                CHECK(post.start == c.post + body * 10 && post.length == 0 &&
                      post.start_affinity == (c.suffix ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                       : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
                CHECK(post.start_affinity == post.end_affinity &&
                      post.roles[0] == LITRYN_AUTHORED_SELECTION_TEXT &&
                      post.roles[1] == LITRYN_AUTHORED_SELECTION_TEXT);
                CHECK(post.kind == (c.marker ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                             : LITRYN_AUTHORED_EDIT_POST_TEXT));
                CHECK(apply_roundtrip(
                    &f, plan, after, strlen(after),
                    (litryn_editor_visual_target){c.marker ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                           : LITRYN_EDITOR_VISUAL_RUN,
                                                  c.run, c.offset},
                    NULL, NULL, NULL));
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }
    return true;
}

static bool document_deletion_refusals(void)
{
    const struct
    {
        const char *source;
        size_t first, start, last, end;
    } cases[] = {
        {"ab\n\n\\unknown{}\n\ncd", 0, 1, 2, 1},
        {"ab\n\n\\format{middle}\n\ncd", 0, 1, 2, 1},
        {"ab\n\n\\unknown{middle}\n\ncd", 0, 1, 1, 1},
        {"ab\n\n-- [ comment ] \n\ncd", 0, 1, 1, 1},
        {"ab\n\n\\strong(size: 2){middle}\n\ncd", 0, 1, 2, 1},
        {"ab\n\na\\strong{}b\n\ncd", 0, 1, 3, 1},
        {"ab\n\n\\blankline(\n-- [comment]\n)\n\ncd", 0, 1, 1, 1},
        {"🇦X\n\nY🇧", 0, 4, 1, 1},
        {"👩‍X\n\nY💻", 0, 7, 1, 1},
        {"aX\n\n\xcc\x81"
         "b",
         0, 1, 1, 0},
        {"ae\xcc\x81"
         "X\n\nYb",
         0, 2, 1, 1},
        {"aX\n\nYb\xff", 0, 1, 1, 1},
        {"-X\n\nY-", 0, 1, 1, 1},
        {"ab\n\n\\tokens(key: hidden)\n\ncd", 0, 1, 1, 1},
    };

    const litryn_authored_edit_capability expected_capabilities[] = {
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET /* Invalid: empty options. */,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
        LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET,
    };
    CHECK(COUNT(cases) == COUNT(expected_capabilities));

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_range_action_request r = deletion_range_request(
            &f, cases[i].first, cases[i].start,
            i < 7 ? litryn_editor_view_run_count(f.view) - 1 : cases[i].last, cases[i].end);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability c;
        litryn_editor_selection_range range;
        const litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &r, &plan, &d, &c, &range, NULL);
        CHECK(status == LITRYN_OK && c == expected_capabilities[i]);
        CHECK(d == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}

static bool document_deletion_lifetime(void)
{
    const char *before = "\\strong{a X}\r\n\r\nMiddle\r\n\r\n\\blankline{}\r\n\r\n\\emph{Y b}";
    const char *after = "\\strong{a }\\emph{\\space{}b}";
    for (size_t detached = 0; detached < 2; ++detached)
    {
        action_fixture f;
        action_fixture frozen;
        CHECK(fixture_build(&f, before, strlen(before)) &&
              fixture_build(&frozen, before, strlen(before)));
        litryn_editor_range_action_request r = deletion_range_request(&f, 0, 2, 2, 1);
        test_allocator_state allocation = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability c;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement work;
        CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&allocation), &r, &plan,
                                                     &d, &c, &range, &work) == LITRYN_OK &&
              plan && d == LITRYN_AUTHORED_EDIT_PREPARED &&
              litryn_authored_text_edit_plan_edit_count(plan) == 2);
        const expected_edit edits[] = {{10, 39, "}\\emph{", 7}, {49, 1, "\\space{}", 8}};
        CHECK(expect_edits(plan, edits, COUNT(edits)));
        size_t footprint_start;
        size_t footprint_length;
        CHECK(litryn_authored_text_edit_plan_footprint(plan, &footprint_start, &footprint_length) ==
                  LITRYN_OK &&
              footprint_start == 10 && footprint_length == 40);
        CHECK(work.authored_edit.document_old_owners == 4 &&
              work.authored_edit.document_new_owners == 1);
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(!allocation.live_count);
        for (size_t fail = 1; fail <= allocation.attempts; ++fail)
        {
            test_allocator_state a = {.fail_on_attempt = fail};
            plan = (void *)(uintptr_t)1;
            d = LITRYN_AUTHORED_EDIT_NOOP;
            c = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            litryn_editor_selection_range saved;
            litryn_editor_range_action_measurement saved_work;
            memset(&range, 0x24, sizeof(range));
            memcpy(&saved, &range, sizeof(range));
            memset(&work, 0x37, sizeof(work));
            memcpy(&saved_work, &work, sizeof(work));
            CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&a), &r, &plan, &d, &c,
                                                         &range,
                                                         &work) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  plan == (void *)(uintptr_t)1 && d == LITRYN_AUTHORED_EDIT_NOOP &&
                  c == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  !memcmp(&saved, &range, sizeof(range)) &&
                  !memcmp(&saved_work, &work, sizeof(work)) && !a.live_count && !a.metadata_error);
        }
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &r, &plan, &d, &c,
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

static bool document_deletion_structure(void)
{
    const struct
    {
        const char *before, *after;
        litryn_editor_visual_target first, last;
        size_t post;
        bool suffix;
    } cases[] = {
        {"One\n\nAnother",
         "ther",
         {LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY, 0, 0},
         {LITRYN_EDITOR_VISUAL_RUN, 1, 3},
         0,
         true},
        {"One\n\nAnother",
         "O",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 1},
         {LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY, 1, 1},
         1,
         false},
        {"\\blankline{}\n\nAb",
         "b",
         {LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0},
         {LITRYN_EDITOR_VISUAL_RUN, 0, 1},
         0,
         true},
        {"Ab\n\n\\blankline{}",
         "A",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 1},
         {LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY, 1, 1},
         1,
         false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].before, strlen(cases[i].before)));
        litryn_editor_range_action_request r = deletion_range_request(&f, 0, 0, 0, 1);
        r.visual = (litryn_editor_visual_range){cases[i].first, cases[i].last};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability c;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &r, &plan, &d, &c,
                                                     &range, NULL) == LITRYN_OK &&
              plan && d == LITRYN_AUTHORED_EDIT_PREPARED);
        const size_t starts[] = {0, 1, 0, 1};
        const size_t removed[] = {8, 11, 15, 15};
        const expected_edit edit = {starts[i], removed[i], "", 0};
        CHECK(c == LITRYN_AUTHORED_EDIT_CAPABLE && expect_edits(plan, &edit, 1));
        litryn_authored_edit_caret post;
        CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK &&
              post.position == cases[i].post &&
              post.affinity == (cases[i].suffix ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
        CHECK(apply_roundtrip(
            &f, plan, cases[i].after, strlen(cases[i].after),
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, cases[i].post}, NULL, NULL,
            NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}
