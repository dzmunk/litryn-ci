/* Independent transactions and post-locations for the restricted empty model. */
static bool paragraph_backward_cases(void)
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
        {"Hello\n\n", "Hello\n\n", "", true, false, 7, 7, 0, 5, 0, 5,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"Hello\n\n\\blankline{}\n\n", "Hello\n\n", "\n\n", true, true, 21, 5, 16, 7, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\\blankline{}", "", "", false, true, 0, 0, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 0, 0},
        {"A\\blankline{}B", "A\n\nB", "\n\n", false, true, 1, 1, 12, 1, 0, 1,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 2, 0},
        {"A\\blankline{}", "A", "", false, true, 1, 1, 12, 1, 0, 1, LITRYN_AUTHORED_EDIT_POST_TEXT,
         LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"A\\blankline{}", "A\n\n", "\n\n", true, true, 13, 1, 12, 3, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\\blankline{}Hello", "Hello", "", false, true, 0, 0, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\\blankline{}   Hello", "Hello", "", false, true, 0, 0, 15, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"\\blankline{}\\blankline{}", "\\blankline{}", "", false, true, 0, 0, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_BLANKLINE, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 1},
        {"\\blankline{}\\blankline{}", "\\blankline{}", "", false, true, 1, 12, 12, 0, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_BLANKLINE, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 1},
        {"\\blankline{}\\blankline{}", "\\blankline{}", "", true, true, 24, 12, 12, 12, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 1},
        {"", "", "", true, false, 0, 0, 0, 0, 0, 0, LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START,
         LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 0, 0},
        {"\n\nHello", "\n\nHello", "", true, false, 2, 2, 0, 2, 0, 0,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, 1, 0},
        {"  Hello  \n\n", "  Hello  \n\n", "", true, false, 11, 11, 0, 7, 0, 5,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"Hello   \n    world\n\n", "Hello   \n    world\n\n", "", true, false, 20, 20, 0, 18, 2, 5,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"é😀\n\n", "é😀\n\n", "", true, false, 8, 8, 0, 6, 0, 6, LITRYN_AUTHORED_EDIT_POST_TEXT,
         LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"A\\space{}\n\n", "A\\space{}\n\n", "", true, false, 11, 11, 0, 9, 1, 1,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 1, 0},
        {"A\r\\blankline{}\nB", "A\n\nB", "\n\n", false, true, 1, 1, 14, 1, 0, 1,
         LITRYN_AUTHORED_EDIT_POST_TEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, 2, 0}};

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
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            const litryn_editor_view *original_view = f.view;
            litryn_editor_action_request request = insert_request(
                &f,
                (litryn_editor_visual_target){cases[i].gap ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                                                           : LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
                                              cases[i].target + (cases[i].gap ? base : 0), 0},
                NULL, 0);
            request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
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
                fprintf(stderr, "backward case=%zu body=%zu refused=%d\n", i, body,
                        edit_capability);
            }
            if (body && (i == 12 || i == 13))
            {
                CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                      edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY &&
                      source_equals(&f, before, strlen(before)));
                fixture_destroy(&f);
                continue;
            }
            CHECK(plan != NULL && disposition == (cases[i].changed ? LITRYN_AUTHORED_EDIT_PREPARED
                                                                   : LITRYN_AUTHORED_EDIT_NOOP));
            const expected_edit edit = {base + cases[i].remove_at, cases[i].remove_length,
                                        cases[i].insert, strlen(cases[i].insert)};
            CHECK(expect_edits(plan, &edit, cases[i].changed ? 1 : 0));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.kind == cases[i].kind && post.start == base + cases[i].post &&
                  post.start_affinity == cases[i].affinity &&
                  post.end_affinity == cases[i].affinity);
            litryn_editor_visual_target target = {
                cases[i].kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                    ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                : cases[i].kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                    ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                    : LITRYN_EDITOR_VISUAL_RUN,
                cases[i].kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START ? base + cases[i].post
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

static bool paragraph_correction_refusals(bool forward)
{
    const struct
    {
        const char *source;
        bool gap;
        size_t target;
    } cases[] = {{"\\strong{a\xffz}\\blankline{}", false, 1},
                 {"A\\blankline{}\\emph{a\xffz}", false, 1},
                 {"\\blankline(\n-- [kee]\n)", false, 0},
                 {"A\n--keep\n\\blankline{}", false, 1},
                 {"\\call{xx}\n\n\\blankline{}", false, 1},
                 {"A{b}\\blankline{}", false, 1},
                 {"\\paragraph{A}\\blankline{}", false, 1},
                 {"\\blankline(3)", false, 0},
                 {"\\blankline{body}", false, 0},
                 {"\\document{\\blankline{}", false, 0},
                 {"a\xffz\n\n", true, 5},
                 {"a\xffz\\blankline{}", false, 1},
                 {"A\\blankline{}a\xffz", false, 1},
                 {"A\\blankline{}\n--keep\nB", false, 1},
                 {"A\r\n\r\n", true, 4},
                 {"  A", true, 1},
                 {"\\strong{A}", true, 9},
                 {"\\blankline{}\\paragraph{A}", false, 0},
                 {"\\blankline{}\n--keep\nB", false, 0},
                 {"\\blankline{}\n\n\\call{xx}", false, 0},
                 {"\n\na\xffz", true, 2},
                 {"\n\n\\space{}\xff", true, 2},
                 {"\\blankline{}", true, 3},
                 {"\r\n\r\nB", true, 3},
                 {"\\document(style:) \\blankline{} ", false, 0}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_action_request request = insert_request(
            &f,
            (litryn_editor_visual_target){cases[i].gap ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                                                       : LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
                                          cases[i].target, 0},
            NULL, 0);
        request.kind =
            forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability edit_capability;
        litryn_editor_action_resolution resolution;
        litryn_result status = litryn_editor_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &edit_capability,
            &resolution, NULL);
        if (status == LITRYN_OK && disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
        {
            fprintf(stderr, "backward refusal %zu accepted\n", i);
        }
        CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT ||
              (status == LITRYN_OK && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED));
        CHECK(plan == NULL && litryn_source_revision(f.source) == 1 &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}

static bool paragraph_correction_validation(bool forward)
{
    action_fixture f;
    CHECK(fixture_build(&f, "Hello\n\n", 7));
    const litryn_authored_text_edit_request valid = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 7,
        .target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START,
        .selection = {7, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    for (size_t variant = 0; variant < 8; ++variant)
    {
        litryn_authored_text_edit_request request = valid;
        if (variant == 0)
        {
            request.replacement_length = 1;
        }
        if (variant == 1)
        {
            request.replacement = "X";
        }
        if (variant == 2)
        {
            request.target_kind = LITRYN_AUTHORED_EDIT_TEXT;
        }
        if (variant == 3)
        {
            request.line_ending = (litryn_authored_edit_line_ending)99;
        }
        if (variant == 4)
        {
            request.selection.end_affinity = (litryn_authored_edit_affinity)99;
        }
        if (variant == 5)
        {
            request.expected_revision = 0;
        }
        if (variant == 6)
        {
            request.source_id.value += 1;
        }
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_editor_action_measurement work;
        litryn_editor_action_measurement saved;
        memset(&work, 0x43, sizeof(work));
        memcpy(&saved, &work, sizeof(work));
        test_allocator_state allocation = {0};
        litryn_result status = litryn_editor_paragraph_correction_plan_create(
            test_allocator_make(&allocation), &request,
            (variant == 7 ? (litryn_authored_correction_direction)99
             : forward    ? LITRYN_AUTHORED_CORRECTION_FORWARD
                          : LITRYN_AUTHORED_CORRECTION_BACKWARD),
            NULL, &plan, &disposition, &capability, &work);
        CHECK(status ==
              (variant == 5 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&work, &saved, sizeof(work)) == 0 && allocation.attempts == 0);
        litryn_authored_correction_side sides[2];
        litryn_authored_correction_side saved_sides[2];
        memset(sides, 0x25, sizeof(sides));
        memcpy(saved_sides, sides, sizeof(sides));
        litryn_authored_edit_measurement stage_work;
        litryn_authored_edit_measurement saved_stage_work;
        memset(&stage_work, 0x37, sizeof(stage_work));
        memcpy(&saved_stage_work, &stage_work, sizeof(stage_work));
        CHECK(litryn_authored_paragraph_correction_stage(
                  test_allocator_make(&allocation), &request,
                  variant == 7 ? (litryn_authored_correction_direction)99
                  : forward    ? LITRYN_AUTHORED_CORRECTION_FORWARD
                               : LITRYN_AUTHORED_CORRECTION_BACKWARD,
                  NULL, sides, &plan, &disposition, &capability, &stage_work) == status);
        CHECK(memcmp(sides, saved_sides, sizeof(sides)) == 0 &&
              memcmp(&stage_work, &saved_stage_work, sizeof(stage_work)) == 0 &&
              plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY && allocation.attempts == 0 &&
              litryn_source_revision(f.source) == 1);
    }
    fixture_destroy(&f);
    return true;
}

static bool paragraph_correction_lifetime(bool forward, bool text_edge)
{
    const char *before = text_edge && !forward ? "\r\n\r\n\\blankline{}\r\n\r\nHello"
                                               : "Hello\r\n\r\n\\blankline{}\r\n\r\n";
    const char *after = text_edge ? "Hello" : "Hello\n\n";
    for (size_t split = 1; split < strlen(before); ++split)
    {
        action_fixture f;
        CHECK(fixture_build(&f, before, strlen(before)));
        litryn_editor_view_destroy(f.view);
        f.view = NULL;
        litryn_authored_sidecar_destroy(f.sidecar);
        f.sidecar = NULL;
        litryn_authored_result_destroy(f.authored);
        f.authored = NULL;
        const litryn_source_edit temporary = {split, 1, "!", 1};
        const litryn_source_edit restore = {split, strlen(before) - split, before + split,
                                            strlen(before) - split};
        CHECK(litryn_source_apply(f.source, 1, &temporary, 1) == LITRYN_OK &&
              litryn_source_apply(f.source, 2, &restore, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 3) == LITRYN_OK &&
              litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) == LITRYN_OK);
        CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                                (litryn_source_id){SOURCE_ID}, &f.authored,
                                                &f.sidecar, NULL) == LITRYN_OK &&
              fixture_make_view(&f));
        litryn_editor_action_request request = insert_request(
            &f,
            (litryn_editor_visual_target){text_edge ? LITRYN_EDITOR_VISUAL_RUN
                                                    : LITRYN_EDITOR_VISUAL_PARAGRAPH_START,
                                          text_edge ? 0
                                          : forward ? 9u
                                                    : 25u,
                                          text_edge && forward ? 5u : 0u},
            NULL, 0);
        request.kind =
            forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        test_allocator_state allocation = {0};
        CHECK(create_plan(test_allocator_make(&allocation), &request, &plan, &resolution, &work));
        size_t attempts = allocation.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        for (size_t fail = 1; split == 1 && fail <= attempts; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
            litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
            litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            litryn_editor_action_resolution saved_resolution;
            memcpy(&saved_resolution, &resolution, sizeof(resolution));
            litryn_editor_action_measurement saved_work;
            memcpy(&saved_work, &work, sizeof(work));
            CHECK(litryn_editor_action_plan_create(
                      test_allocator_make(&state), &request, &plan, &disposition, &capability,
                      &edit_capability, &resolution, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_EDITOR_ACTION_CAPABLE &&
                  edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                  memcmp(&saved_resolution, &resolution, sizeof(resolution)) == 0 &&
                  memcmp(&saved_work, &work, sizeof(work)) == 0 && state.live_count == 0 &&
                  state.allocations == state.deallocations);
        }
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        if (split % 2 == 0)
        {
            CHECK(apply_roundtrip(
                &f, plan, after, strlen(after),
                (litryn_editor_visual_target){text_edge ? LITRYN_EDITOR_VISUAL_RUN
                                                        : LITRYN_EDITOR_VISUAL_PARAGRAPH_START,
                                              text_edge ? 0u : 7u, text_edge && forward ? 5u : 0u},
                NULL, NULL, NULL));
        }
        else
        {
            litryn_source *source = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed);
            unsigned char bytes[13];
            CHECK(litryn_source_copy(source, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                  memcmp(bytes, after, strlen(after)) == 0);
            litryn_source_destroy(source);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool paragraph_correction_work(bool forward)
{
    const size_t owners[] = {0, 10, 1000};
    for (size_t n = 0; n < COUNT(owners); ++n)
    {
        size_t length = owners[n] * 7 + 7;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        for (size_t i = 0; i < owners[n]; ++i)
        {
            memcpy(bytes + (i + (forward ? 1u : 0u)) * 7, forward ? "\n\nOther" : "Other\n\n", 7);
        }
        memcpy(bytes + (forward ? 0 : owners[n] * 7), forward ? "\n\nHello" : "Hello\n\n", 7);
        for (size_t persistent = 0; persistent < 2; ++persistent)
        {
            action_fixture f;
            CHECK(fixture_build(&f, bytes, length));
            if (persistent)
            {
                const litryn_editor_view_request current = {f.source,    f.syntax, f.authored,
                                                            {SOURCE_ID}, 1,        length};
                litryn_editor_view *prepared = NULL;
                litryn_editor_view_preparation_measurement preparation;
                CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view,
                                                            &current, &prepared,
                                                            &preparation) == LITRYN_OK &&
                      prepared != NULL);
                litryn_editor_view_destroy(f.view);
                f.view = prepared;
            }
            litryn_editor_action_request request =
                insert_request(&f,
                               (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_PARAGRAPH_START,
                                                             forward ? 2u : length, 0},
                               NULL, 0);
            request.kind = forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD
                                   : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability edit_capability;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                   &disposition, &capability, &edit_capability,
                                                   &resolution, &work) == LITRYN_OK &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP);
            litryn_authored_edit_caret caret;
            CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                  caret.position == (forward ? 2u : length - 2));
            litryn_editor_caret_location_disposition found;
            litryn_editor_caret_location_reason reason;
            litryn_editor_visual_target target;
            litryn_editor_caret_location_measurement lookup;
            CHECK(litryn_editor_caret_locate_source(
                      litryn_allocator_system(), f.view, f.source, (litryn_source_id){SOURCE_ID}, 1,
                      length, caret, &found, &reason, &target, &lookup) == LITRYN_OK &&
                  found == LITRYN_EDITOR_CARET_LOCATION_FOUND);
            CHECK(work.caret_maps_built == 0 && lookup.caret_maps_built == 0 &&
                  work.authored_edit.authored_records_inspected < 100 &&
                  work.authored_edit.context_bytes_inspected < 128 &&
                  work.correction_boundaries[forward ? 1 : 0].bytes_decoded == 5 &&
                  work.correction_boundaries[forward ? 0 : 1].bytes_decoded == 0);
            printf("paragraph correction direction=%s storage=%s owners=%zu records=%zu source=%zu "
                   "validated=%zu "
                   "allocations=%zu directories=%zu pages=%zu\n",
                   forward ? "forward" : "backward", persistent ? "persistent" : "flat", owners[n],
                   work.authored_edit.authored_records_inspected,
                   work.authored_edit.context_bytes_inspected,
                   work.correction_boundaries[forward ? 1 : 0].bytes_decoded,
                   work.authored_edit.allocation_calls, lookup.directory_nodes_probed,
                   lookup.page_owners_probed);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}

static bool paragraph_correction_endings(bool forward, bool text_edge)
{
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t body = 0; body < 2; ++body)
    {
        for (size_t e = 0; e < 3; ++e)
        {
            char before[128];
            char after[128];
            char padding[8];
            const char *open = body ? "\\document\n" : "";
            const char *close = body ? "" : "";
            size_t base = body ? 10u : 0u;
            snprintf(before, sizeof(before), "%sA\\blankline{}B%s", open, close);
            snprintf(padding, sizeof(padding), "%s%s", endings[e], endings[e]);
            snprintf(after, sizeof(after), "%sA%sB%s", open, padding, close);
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_action_request request = insert_request(
                &f,
                (litryn_editor_visual_target){
                    text_edge ? LITRYN_EDITOR_VISUAL_RUN : LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
                    text_edge ? (forward ? 0u : 1u) : 1u, text_edge && forward ? 1u : 0u},
                NULL, 0);
            request.kind = forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD
                                   : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            request.line_ending = (litryn_authored_edit_line_ending)e;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            const expected_edit edit = {base + 1, 12, padding, strlen(padding)};
            CHECK(expect_edits(plan, &edit, 1));
            litryn_authored_edit_caret caret;
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                                forward != text_edge ? 1u : 0u,
                                                                forward != text_edge ? 0u : 1u},
                                  &caret, NULL, NULL));
            CHECK(caret.position == base + 1 + (forward != text_edge ? strlen(padding) : 0) &&
                  caret.affinity == (forward != text_edge ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                          : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    }
    return true;
}
