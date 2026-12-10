/* Independent transactions and post-locations for the restricted empty model. */
static bool paragraph_forward_cases(void)
{
    const struct
    {
        const char *before, *after, *insert;
        bool gap, changed;
        size_t target, remove_at, remove_length, post, run, display;
        litryn_authored_edit_post_kind kind;
        litryn_authored_edit_affinity affinity;
        size_t blocks, markers;
    } cases[] = {
        {"\\strong{A\n-- kee\nB}\\blankline{}", "\\strong{A\n-- kee\nB}", "", false, true, 1, 19,
         12, 18, 2, 1, LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"\n\nHello", "\n\nHello", "", true, false, 2, 2, 0, 2, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"A\n\n\\blankline{}\n\nB", "A\n\nB", "\n\n", true, true, 3, 1, 16, 3, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 2, 0},
        {"A\\blankline{}B", "A\n\nB", "\n\n", false, true, 1, 1, 12, 3, 1, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 2, 0},
        {"\\blankline{}B", "B", "", false, true, 0, 0, 12, 0, 0, 0, LITRYN_AUTHORED_EDIT_POST_TEXT,
         LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\\blankline{}B", "\n\nB", "\n\n", true, true, 0, 0, 12, 2, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\\blankline{}", "", "", false, true, 0, 0, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 0, 0},
        {"Hello\n\n", "Hello\n\n", "", true, false, 7, 7, 0, 7, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"", "", "", true, false, 0, 0, 0, 0, 0, 0, LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START,
         LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 0, 0},
        {"A\\blankline{}", "A", "", false, true, 1, 1, 12, 1, 0, 1, LITRYN_AUTHORED_EDIT_POST_TEXT,
         LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"\\blankline{}\\blankline{}", "\\blankline{}", "", false, true, 0, 0, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_BLANKLINE, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 1},
        {"\\blankline{}\\blankline{}", "\\blankline{}", "", false, true, 1, 12, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_BLANKLINE, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 1},
        {"\\blankline{}\\blankline{}", "\\blankline{}", "", true, true, 0, 0, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 1},
        {"\\blankline{}   Hello", "Hello", "", false, true, 0, 0, 15, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\n\n  Hello  ", "\n\n  Hello  ", "", true, false, 2, 2, 0, 4, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\n\nHello   \n    world", "\n\nHello   \n    world", "", true, false, 2, 2, 0, 2, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\n\né😀", "\n\né😀", "", true, false, 2, 2, 0, 2, 0, 0, LITRYN_AUTHORED_EDIT_POST_TEXT,
         LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\n\n\\space{}A", "\n\n\\space{}A", "", true, false, 2, 2, 0, 2, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"A\r\\blankline{}\nB", "A\n\nB", "\n\n", false, true, 1, 1, 14, 3, 1, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 2, 0}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t body = 0; body < 2; ++body)
        {
            char before[256];
            char after[256];
            snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", cases[i].before,
                     body ? "" : "");
            snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[i].after,
                     body ? "" : "");
            size_t base = body ? 10u : 0u;
            const bool beside_configuration = body && i == 5;
            const size_t expected_post = base + (beside_configuration ? 0 : cases[i].post);
            if (beside_configuration)
                snprintf(after, sizeof(after), "\\document\nB");
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            const litryn_editor_view *original_view = f.view;
            litryn_editor_action_request request = insert_request(
                &f,
                (litryn_editor_visual_target){cases[i].gap ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                                                           : LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
                                              cases[i].target + (cases[i].gap ? base : 0), 0},
                NULL, 0);
            request.kind = LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability edit_capability;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                   &disposition, &capability, &edit_capability,
                                                   &resolution, &work) == LITRYN_OK);
            if (plan == NULL)
            {
                fprintf(stderr, "forward case=%zu body=%zu refused=%d\n", i, body, edit_capability);
            }
            CHECK(plan != NULL && disposition == (cases[i].changed ? LITRYN_AUTHORED_EDIT_PREPARED
                                                                   : LITRYN_AUTHORED_EDIT_NOOP));
            const expected_edit edit = {base + cases[i].remove_at, cases[i].remove_length,
                                        beside_configuration ? "" : cases[i].insert,
                                        beside_configuration ? 0 : strlen(cases[i].insert)};
            CHECK(expect_edits(plan, &edit, cases[i].changed ? 1 : 0));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.kind == cases[i].kind && post.start == expected_post &&
                  post.start_affinity == cases[i].affinity &&
                  post.end_affinity == cases[i].affinity);
            litryn_editor_visual_target target = {
                cases[i].kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                    ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                : cases[i].kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                    ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                    : LITRYN_EDITOR_VISUAL_RUN,
                cases[i].kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START ? expected_post
                                                                           : cases[i].run,
                cases[i].display};
            if (cases[i].changed)
            {
                CHECK(apply_roundtrip(&f, plan, after, strlen(after), target, NULL, NULL, NULL));
            }
            else
            {
                bool changed = true;
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      !changed && f.view == original_view &&
                      litryn_source_revision(f.source) == 1 &&
                      oracle_equal(&f, before, strlen(before)));
            }
            CHECK(litryn_editor_view_block_count(f.view) == cases[i].blocks);
            for (size_t b = 0; b < cases[i].blocks; ++b)
            {
                litryn_editor_view_block block;
                CHECK(litryn_editor_view_block_at(f.view, b, &block) == LITRYN_OK &&
                      block.kind == (cases[i].markers ? LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE
                                                      : LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH));
            }
            CHECK(work.caret_maps_built == 0);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    }
    return true;
}

/* Separate growing Text and source-gap work; no publication is included. */
static bool paragraph_correction_domains(void)
{
    const size_t widths[] = {2, 100, 10000};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        for (size_t w = 0; w < COUNT(widths); ++w)
        {
            const size_t text_length = axis ? 5 : widths[w];
            const size_t gap_length = axis ? widths[w] : 2;
            const size_t length = text_length + gap_length;
            char *bytes = NULL;
            CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) ==
                  LITRYN_OK);
            for (size_t forward = 0; forward < 2; ++forward)
            {
                memset(bytes + (forward ? gap_length : 0), 'a', text_length);
                memset(bytes + (forward ? 0 : text_length), '\n', gap_length);
                for (size_t persistent = 0; persistent < 2; ++persistent)
                {
                    action_fixture f;
                    CHECK(fixture_build(&f, bytes, length));
                    if (persistent)
                    {
                        const litryn_editor_view_request current = {
                            f.source, f.syntax, f.authored, {SOURCE_ID}, 1, length};
                        litryn_editor_view *prepared = NULL;
                        litryn_editor_view_preparation_measurement preparation;
                        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(),
                                                                    f.view, &current, &prepared,
                                                                    &preparation) == LITRYN_OK);
                        litryn_editor_view_destroy(f.view);
                        f.view = prepared;
                    }
                    litryn_editor_action_request request = insert_request(
                        &f,
                        (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_PARAGRAPH_START,
                                                      forward ? gap_length : length, 0},
                        NULL, 0);
                    request.kind = forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD
                                           : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    litryn_editor_action_capability capability;
                    litryn_authored_edit_capability edit_capability;
                    litryn_editor_action_resolution resolution;
                    litryn_editor_action_measurement work;
                    CHECK(litryn_editor_action_plan_create(
                              litryn_allocator_system(), &request, &plan, &disposition, &capability,
                              &edit_capability, &resolution, &work) == LITRYN_OK &&
                          plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP);
                    litryn_authored_edit_caret caret;
                    CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                          caret.position == (forward ? gap_length : text_length));
                    litryn_editor_caret_location_disposition found;
                    litryn_editor_caret_location_reason reason;
                    litryn_editor_visual_target target;
                    litryn_editor_caret_location_measurement lookup;
                    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), f.view,
                                                            f.source, (litryn_source_id){SOURCE_ID},
                                                            1, length, caret, &found, &reason,
                                                            &target, &lookup) == LITRYN_OK &&
                          found == LITRYN_EDITOR_CARET_LOCATION_FOUND &&
                          lookup.caret_maps_built == 0);
                    CHECK(work.correction_boundaries[forward ? 1 : 0].bytes_decoded ==
                              text_length &&
                          work.caret_maps_built == 0);
                    printf("correction forward=%zu persistent=%zu text=%zu gap=%zu source=%zu "
                           "decoded=%zu allocations=%zu directories=%zu pages=%zu\n",
                           forward, persistent, text_length, gap_length,
                           work.authored_edit.context_bytes_inspected,
                           work.correction_boundaries[forward ? 1 : 0].bytes_decoded,
                           work.authored_edit.allocation_calls, lookup.directory_nodes_probed,
                           lookup.page_owners_probed);
                    litryn_authored_text_edit_plan_destroy(plan);
                    fixture_destroy(&f);
                }
            }
            litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
        }
    }
    return true;
}

static bool paragraph_correction_seams(bool text_edge, bool backward)
{
    const struct
    {
        const char *before, *after, *insert;
        litryn_authored_edit_line_ending ending;
        size_t removed, post;
    } cases[] = {
        {"A\r\\blankline{}\nB", "A\r\rB", "\r\r", LITRYN_AUTHORED_EDIT_LINE_CR, 14, 3},
        {"A\r\\blankline{}\nB", "A\r\n\r\nB", "\r\n\r\n", LITRYN_AUTHORED_EDIT_LINE_CRLF, 14, 5},
        {"A\r\\blankline{}B", "A\n\nB", "\n\n", LITRYN_AUTHORED_EDIT_LINE_LF, 13, 3},
        {"A\\blankline{}\nB", "A\r\rB", "\r\r", LITRYN_AUTHORED_EDIT_LINE_CR, 13, 3},
        {"A\n\\blankline{}\nB", "A\r\n\r\nB", "\r\n\r\n", LITRYN_AUTHORED_EDIT_LINE_CRLF, 14, 5},
    };

    for (size_t body = 0; body < 2; ++body)
    {
        for (size_t i = 0; i < COUNT(cases); ++i)
        {
            char before[128];
            char after[128];
            snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", cases[i].before,
                     body ? "" : "");
            snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[i].after,
                     body ? "" : "");
            size_t base = body ? 10u : 0u;
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_action_request request = insert_request(
                &f,
                (litryn_editor_visual_target){
                    text_edge ? LITRYN_EDITOR_VISUAL_RUN : LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
                    text_edge ? (backward ? 1u : 0u) : 1u, text_edge && !backward ? 1u : 0u},
                NULL, 0);
            request.kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                    : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            request.line_ending = cases[i].ending;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            const expected_edit edit = {base + 1, cases[i].removed, cases[i].insert,
                                        strlen(cases[i].insert)};
            CHECK(expect_edits(plan, &edit, 1));
            litryn_authored_edit_caret caret;
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                                text_edge && !backward ? 0u : 1u,
                                                                text_edge && !backward ? 1u : 0u},
                                  &caret, NULL, NULL) &&
                  caret.position == base + (text_edge && !backward ? 1u : cases[i].post) &&
                  caret.affinity == (text_edge && !backward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                            : LITRYN_AUTHORED_EDIT_BEFORE_NEXT));
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    }
    return true;
}
