/* Independent source/caret witnesses for the default formatted writing domain. */
static bool formatted_paragraph_actions(void)
{
    const struct
    {
        const char *source, *after, *insert;
        size_t run, offset, start, removed, post, post_run, post_offset;
        litryn_editor_action_kind kind;
        bool before, marker;
    } cases[] = {
        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hllo \\strong{Litryn} — café λ 😀 *.", "", 0, 2,
         1, 1, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hello \\strong{Liryn} — café λ 😀 *.", "", 1, 3,
         16, 1, 16, 1, 2, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hello \\strong{Litryn} — caé λ 😀 *.", "", 2, 8,
         28, 1, 28, 2, 7, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hello \\strong{Lit\n\nryn} — café λ 😀 *.",
         "\n\n", 1, 3, 17, 0, 19, 2, 0, LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, true, false},
        {"a\\emph{bc}d", "a\\emph{c}d", "", 1, 0, 7, 1, 7, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\strong{bc}d", "a\\strong{b}d", "", 1, 2, 10, 1, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"\\strong{X}", "\\blankline{}", "\\blankline{}", 0, 1, 0, 10, 0, 0, 0,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, true, true},
        {"a\\strong{X}b", "ab", "", 1, 1, 1, 10, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
         false, false},
        {"Hello \\strong{X} world", "Hello \\space{}world", "\\space{}", 1, 1, 6, 11, 6, 0, 6,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"\\emph{\\strong{X}}", "\\blankline{}", "\\blankline{}", 0, 0, 0, 17, 0, 0, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, true},
        {"a\\strong{e\xcc\x81z}b", "a\\strong{z}b", "", 1, 3, 9, 3, 9, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, true, false},
        {"a\\emph{👩‍💻z}b", "a\\emph{z}b", "", 1, 11, 7, 11, 7, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, true, false},
        {"\\strong{\\emph{abcd}}", "\\strong{\\emph{ab\n\ncd}}", "\n\n", 0, 2, 16, 0, 18, 1, 0,
         LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, true, false},
        {"a\\strong{\\space{}}b", "ab", "", 1, 1, 1, 17, 1, 0, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{bc}d", "a\n\n\\strong{bc}d", "\n\n", 1, 0, 1, 0, 11, 1, 0,
         LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, true, false},
        {"a\\strong{bc}d", "a\\strong{bc}\n\nd", "\n\n", 1, 2, 12, 0, 14, 2, 0,
         LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, true, false},
        {"head \\strong{X}", "head\\space{}", "\\space{}", 1, 1, 4, 11, 12, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn} tail", "Hello \\strong{Litryn}\n\n tail", "\n\n", 1, 6, 21, 0, 24,
         2, 0, LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, true, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.", "Hello \\strong{Litry}— café λ 😀 *.", "", 1, 6,
         19, 1, 19, 1, 5, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.", "Hello \\strong{Litryn} café λ 😀 *.", "", 1, 6,
         21, 3, 21, 2, 0, LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.", "Hello \\strong{Litry}— café λ 😀 *.", "", 2, 0,
         19, 1, 19, 1, 5, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.", "Hello \\strong{Litryn} café λ 😀 *.", "", 2, 0,
         21, 3, 21, 2, 0, LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.  \\blankline{}",
         "Hello \\strong{Litry}— café λ 😀 *.  \\blankline{}", "", 1, 6, 19, 1, 19, 1, 5,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.  \\blankline{}",
         "Hello \\strong{Litryn} café λ 😀 *.  \\blankline{}", "", 1, 6, 21, 3, 21, 2, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.  \\blankline{}",
         "Hello \\strong{Litry}— café λ 😀 *.  \\blankline{}", "", 2, 0, 19, 1, 19, 1, 5,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"Hello \\strong{Litryn}— café λ 😀 *.  \\blankline{}",
         "Hello \\strong{Litryn} café λ 😀 *.  \\blankline{}", "", 2, 0, 21, 3, 21, 2, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\strong{bc}d", "a\\strong{c}d", "", 0, 1, 9, 1, 9, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\strong{bc}d", "a\\strong{c}d", "", 1, 0, 9, 1, 9, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\strong{bc}d", "a\\strong{b}d", "", 1, 2, 10, 1, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{bc}d", "a\\strong{bc}", "", 1, 2, 12, 1, 11, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{bc}d", "a\\strong{b}d", "", 2, 0, 10, 1, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{bc}d", "a\\strong{bc}", "", 2, 0, 12, 1, 11, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{X}b", "ab", "", 1, 1, 1, 10, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
         false, false},
        {"a\\strong{X}b", "ab", "", 2, 0, 1, 10, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
         false, false},
        {"a\\emph{bc}d", "a\\emph{c}d", "", 0, 1, 7, 1, 7, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\emph{bc}d", "a\\emph{c}d", "", 1, 0, 7, 1, 7, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\emph{bc}d", "a\\emph{b}d", "", 1, 2, 8, 1, 8, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\emph{bc}d", "a\\emph{bc}", "", 1, 2, 10, 1, 9, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\emph{bc}d", "a\\emph{b}d", "", 2, 0, 8, 1, 8, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\emph{bc}d", "a\\emph{bc}", "", 2, 0, 10, 1, 9, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\emph{X}b", "ab", "", 1, 1, 1, 8, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false,
         false},
        {"a\\emph{X}b", "ab", "", 2, 0, 1, 8, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false,
         false},
        {"a\\strong{bc}d", "a\\strong{c}d", "", 0, 1, 9, 1, 9, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\strong{bc}d", "a\\strong{c}d", "", 1, 0, 9, 1, 9, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
        {"a\\strong{bc}d", "a\\strong{b}d", "", 1, 2, 10, 1, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{bc}d", "a\\strong{bc}", "", 1, 2, 12, 1, 11, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{bc}d", "a\\strong{b}d", "", 2, 0, 10, 1, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{bc}d", "a\\strong{bc}", "", 2, 0, 12, 1, 11, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{X}b", "ab", "", 1, 1, 1, 10, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
         false, false},
        {"a\\strong{X}b", "ab", "", 2, 0, 1, 10, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
         false, false},
        {"a\\strong{b}\\emph{c}d", "a\\emph{c}d", "", 1, 1, 1, 10, 1, 0, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{b}\\emph{c}d", "a\\strong{b}d", "", 1, 1, 11, 8, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{b}\\emph{c}d", "a\\emph{c}d", "", 2, 0, 1, 10, 1, 0, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{b}\\emph{c}d", "a\\strong{b}d", "", 2, 0, 11, 8, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{\\emph{bc}}d", "a\\strong{\\emph{b}}d", "", 2, 0, 16, 1, 16, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{\\emph{bc}}d", "a\\strong{\\emph{bc}}", "", 1, 2, 19, 1, 17, 1, 2,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, false, false},
        {"a\\strong{\\space{}}b", "ab", "", 2, 0, 1, 17, 1, 0, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{é}b", "ab", "", 2, 0, 1, 12, 1, 0, 1, LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
         false, false},
        {"a\\strong{b\\newline{}}d", "a\\strong{b}d", "", 3, 0, 10, 10, 10, 1, 1,
         LITRYN_EDITOR_ACTION_DELETE_BACKWARD, false, false},
        {"a\\strong{\\newline{}b}d", "a\\strong{b}d", "", 0, 1, 9, 10, 9, 1, 0,
         LITRYN_EDITOR_ACTION_DELETE_FORWARD, true, false},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
        for (size_t body = 0; body < 2; ++body)
        {
            char source[256];
            char after[256];
            snprintf(source, sizeof(source), "%s%s%s", body ? "\\document\n" : "", cases[c].source,
                     body ? "" : "");
            snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[c].after,
                     body ? "" : "");
            action_fixture f;
            CHECK(fixture_build(&f, source, strlen(source)));
            litryn_editor_action_request request =
                insert_request(&f,
                               (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[c].run,
                                                             cases[c].offset},
                               NULL, 0);
            request.kind = cases[c].kind;
            if (request.kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK)
                request.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            CHECK(expect_edits(plan,
                               &(expected_edit){(body ? 10 : 0) + cases[c].start, cases[c].removed,
                                                cases[c].insert, strlen(cases[c].insert)},
                               1));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
            if (post.start != (body ? 10 : 0) + cases[c].post)
                fprintf(stderr, "post actual %zu expected %zu\n", post.start,
                        (body ? 10 : 0) + cases[c].post);
            CHECK(post.start == (body ? 10 : 0) + cases[c].post &&
                  post.start_affinity == (cases[c].before ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                          : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
            CHECK(post.kind == (cases[c].marker ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                                : LITRYN_AUTHORED_EDIT_POST_TEXT));
            CHECK(sweep_action_allocations(request));
            if (body == 0 && (c == 1 || c == 3 || c == 6))
            {
                action_fixture old;
                action_fixture current;
                CHECK(fixture_build(&old, source, strlen(source)) &&
                      fixture_build(&current, source, strlen(source)));
                litryn_editor_action_request copy =
                    insert_request(&current, request.target, NULL, 0);
                copy.kind = request.kind;
                if (copy.kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK)
                    copy.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
                litryn_authored_text_edit_plan *owned = NULL;
                CHECK(create_plan(litryn_allocator_system(), &copy, &owned, &resolution, NULL));
                CHECK(immutable_transition(&current, &old, owned, after));
                litryn_authored_text_edit_plan_destroy(owned);
                fixture_destroy(&old);
                fixture_destroy(&current);
            }
            CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
            CHECK(apply_roundtrip(
                &f, plan, after, strlen(after),
                (litryn_editor_visual_target){cases[c].marker ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                              : LITRYN_EDITOR_VISUAL_RUN,
                                              cases[c].post_run, cases[c].post_offset},
                NULL, NULL, NULL));
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    return true;
}

static bool formatted_storage_and_work(bool full)
{
    const char *source = "a\\strong{ze\xcc\x81}b";
    const char *after = "a\\strong{z}b";
    for (size_t split = 0; split <= strlen(source); ++split)
    {
        action_fixture f;
        CHECK(fixture_build(&f, source, strlen(source)));
        const litryn_source_edit add = {split, 0, "!", 1};
        const litryn_source_edit remove = {split, 1, NULL, 0};
        CHECK(litryn_source_apply(f.source, 1, &add, 1) == LITRYN_OK &&
              litryn_source_apply(f.source, 2, &remove, 1) == LITRYN_OK && replacement_rebuild(&f));
        if (split % 2 == 0)
            CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 2, 0}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, NULL));
        if (split % 2 == 0)
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1},
                                  NULL, NULL, NULL));
        else
        {
            litryn_source *retained = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            char bytes[64];
            CHECK(litryn_authored_text_edit_plan_apply(plan, retained, &changed) == LITRYN_OK &&
                  changed);
            CHECK(litryn_source_copy(retained, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                  memcmp(bytes, after, strlen(after)) == 0);
            litryn_source_destroy(retained);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    const size_t owner_counts[] = {0, 10, 1000};
    const size_t widths[] = {8, 128, 65536};
    for (size_t o = 0; o < (full ? COUNT(owner_counts) : 2); ++o)
        for (size_t w = 0; w < (full ? COUNT(widths) : 1); ++w)
            for (size_t persistent = 0; persistent < 2; ++persistent)
                for (size_t boundary = 0; boundary < 2; ++boundary)
                {
                    const size_t owners = owner_counts[o];
                    const size_t width = widths[w];
                    const size_t length = owners * 7 + width + 12;
                    char *bytes = NULL;
                    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) ==
                          LITRYN_OK);
                    for (size_t i = 0; i < owners; ++i)
                        memcpy(bytes + i * 7, "Other\n\n", 7);
                    memset(bytes + owners * 7, 'a', width);
                    memcpy(bytes + owners * 7 + width, "\\strong{bc}d", 12);
                    action_fixture f;
                    CHECK(fixture_build(&f, bytes, length));
                    litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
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
                        (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                      owners + 1 + boundary, boundary ? 0 : 1},
                        NULL, 0);
                    request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_editor_action_resolution resolution;
                    litryn_editor_action_measurement work;
                    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution,
                                      &work));
                    CHECK(work.deletion.original.bytes_decoded == width + 3 &&
                          work.deletion.surviving.bytes_decoded == width + 3);
                    CHECK(work.deletion.allocation_calls == 0 &&
                          work.deletion.text_buffer_bytes_copied == 0);
                    printf("formatted discovery owner_contexts=%zu owner_events=%zu "
                           "stage_contexts=%zu stage_events=%zu original_pairs=%zu "
                           "survivor_pairs=%zu\n",
                           work.deletion_ownership.profile_contexts_inspected,
                           work.deletion_ownership.profile_events_inspected,
                           work.authored_edit.profile_contexts_inspected,
                           work.authored_edit.profile_events_inspected,
                           work.deletion.original.boundary_calls,
                           work.deletion.surviving.boundary_calls);
                    CHECK(work.deletion_ownership.profile_contexts_inspected == 5 &&
                          work.deletion_ownership.profile_events_inspected ==
                              (boundary ? 20u : 10u));
                    printf("formatted leaf owners=%zu width=%zu persistent=%zu boundary=%zu "
                           "original=%zu survivor=%zu "
                           "contexts=%zu events=%zu source_copied=%zu syntax=%zu "
                           "profile_allocations=%zu "
                           "plan_allocations=%zu directories=%zu pages=%zu\n",
                           owners, width, persistent, boundary,
                           work.deletion.original.bytes_decoded,
                           work.deletion.surviving.bytes_decoded,
                           work.deletion_ownership.profile_contexts_inspected +
                               work.authored_edit.profile_contexts_inspected,
                           work.deletion_ownership.profile_events_inspected +
                               work.authored_edit.profile_events_inspected,
                           work.deletion_ownership.source_bytes_copied +
                               work.authored_edit.source_bytes_copied,
                           work.deletion_ownership.syntax_records_inspected +
                               work.authored_edit.syntax_records_inspected,
                           work.deletion_ownership.profile_allocation_calls +
                               work.authored_edit.profile_allocation_calls,
                           work.deletion_ownership.allocation_calls +
                               work.authored_edit.allocation_calls,
                           work.caret_query.record_directory_nodes,
                           work.caret_query.record_page_owners);
                    litryn_authored_text_edit_plan_destroy(plan);
                    fixture_destroy(&f);
                }
    return true;
}

/* A logical cluster may straddle fixed scopes but mutation still needs one Text
 * owner. Neither the internal coincident endpoints nor the surrounding endpoints
 * authorize partial deletion. Invalid suffix decoding remains mandatory. */
static bool formatted_boundary_refusals(void)
{
    const struct
    {
        const char *source;
        size_t run, offset;
    } cases[] = {
        {"ae\\strong{́}b", 0, 2},           {"ae\\strong{́}b", 1, 0},
        {"ae\\strong{́}b", 0, 1},           {"ae\\strong{́}b", 2, 0},
        {"a\\strong{e}́b", 1, 1},           {"a\\strong{e}́b", 2, 0},
        {"a\\strong{👩}‍💻b", 1, 4}, {"a\\strong{👩}‍💻b", 2, 0},
        {"a🇦\\strong{🇧}b", 0, 5},          {"a🇦\\strong{🇧}b", 1, 0},
        {"a\\strong{b}d\xff", 0, 1},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
        for (size_t back = 0; back < 2; ++back)
        {
            /* At the cluster's exterior only the direction into it must refuse. */
            if ((c == 2 && back) || (c == 3 && !back))
                continue;
            action_fixture f;
            CHECK(fixture_build(&f, cases[c].source, strlen(cases[c].source)));
            litryn_editor_action_request request =
                insert_request(&f,
                               (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[c].run,
                                                             cases[c].offset},
                               NULL, 0);
            request.kind =
                back ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability edit_capability;
            litryn_editor_action_resolution resolution;
            CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                   &disposition, &capability, &edit_capability,
                                                   &resolution, NULL) == LITRYN_OK);
            CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                  capability != LITRYN_EDITOR_ACTION_CAPABLE &&
                  litryn_source_revision(f.source) == 1);
            fixture_destroy(&f);
        }
    return true;
}

/* Proved body edges are no-ops, independently of Text topology. */
static bool formatted_outer_edge_noops(void)
{
    const struct
    {
        const char *source;
        size_t last_run, last_offset, start, end;
    } cases[] = {
        {"Hello", 0, 5, 0, 5},
        {"\\strong{Hello}", 0, 5, 8, 13},
        {"\\emph{Hello}", 0, 5, 6, 11},
        {"\\strong{Hello}", 0, 5, 8, 13},
        {"\\strong{\\emph{Hello}}", 0, 5, 14, 19},
        {"a\\strong{b}c", 2, 1, 0, 12},
        {"\\newline{}\\strong{Hello}\\newline{}", 2, 1, 0, 34},
        {"\\space{}\\emph{Hi}\\space{}", 2, 1, 0, 25},
        {"Hello \\strong{Litryn} — café λ 😀 \\*.", 4, 1, 0, 43},
        {"\n \t\\strong{Hello}", 0, 5, 11, 16},
    };

    const char *leading[] = {"", " \t\n", "\xef\xbb\xbf \n"};
    for (size_t c = 0; c < COUNT(cases); ++c)
        for (size_t body = 0; body < 2; ++body)
            for (size_t trivia = 0; trivia < COUNT(leading); ++trivia)
                for (size_t back = 0; back < 2; ++back)
                {
                    char source[256];
                    snprintf(source, sizeof(source), "%s%s%s%s%s", leading[trivia],
                             body ? "\\document\n" : "", cases[c].source, trivia ? " \t\r\n" : "",
                             body ? "" : "");
                    action_fixture f;
                    CHECK(fixture_build(&f, source, strlen(source)));
                    const size_t position = strlen(leading[trivia]) + (body ? 10u : 0u) +
                                            (back ? cases[c].start : cases[c].end);
                    litryn_editor_action_request request =
                        insert_request(&f,
                                       (litryn_editor_visual_target){
                                           LITRYN_EDITOR_VISUAL_RUN, back ? 0 : cases[c].last_run,
                                           back ? 0 : cases[c].last_offset},
                                       NULL, 0);
                    request.kind = back ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                        : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                    test_allocator_state allocation = {0};
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    litryn_editor_action_capability capability;
                    litryn_authored_edit_capability edit_capability;
                    litryn_editor_action_resolution resolution;
                    litryn_editor_action_measurement work;
                    CHECK(litryn_editor_action_plan_create(
                              test_allocator_make(&allocation), &request, &plan, &disposition,
                              &capability, &edit_capability, &resolution, &work) == LITRYN_OK);
                    if (body && back)
                        if (body && back)
                        {
                            /* Configuration is a preceding structural owner, so this is
                             * a protected join boundary, not the beginning of the document. */
                            CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                                  edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION);
                            CHECK(litryn_source_revision(f.source) == 1);
                            fixture_destroy(&f);
                            continue;
                        }
                    CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                          capability == LITRYN_EDITOR_ACTION_CAPABLE &&
                          edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                          litryn_authored_text_edit_plan_edit_count(plan) == 0);
                    bool proof = true, changed = true;
                    litryn_authored_handle owner;
                    size_t bytes = SIZE_MAX;
                    size_t spans = SIZE_MAX;
                    CHECK(litryn_authored_text_edit_plan_deletion_proof(
                              plan, f.authored, f.source, NULL, &proof, &owner, &bytes, &spans) ==
                              LITRYN_OK &&
                          !proof && bytes == 0 && spans == 0);
                    litryn_authored_edit_caret caret;
                    CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                          caret.position == position &&
                          caret.affinity == (back ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                  : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS) &&
                          caret.position == resolution.source_caret.position &&
                          caret.affinity == resolution.source_caret.affinity);
                    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
                              LITRYN_OK &&
                          !changed && litryn_source_revision(f.source) == 1 &&
                          source_equals(&f, source, strlen(source)));
                    const size_t attempts = allocation.attempts;
                    litryn_authored_text_edit_plan_destroy(plan);
                    CHECK(allocation.live_count == 0 && work.deletion.original.bytes_decoded > 0 &&
                          work.deletion.surviving.bytes_decoded == 0 &&
                          work.authored_edit.allocation_calls > 0);
                    if (trivia == 0 && back)
                        printf("outer-edge case=%zu body=%zu unicode=%zu contexts=%zu events=%zu "
                               "validation_bytes=%zu plan_allocations=%zu total_allocations=%zu\n",
                               c, body, work.deletion.original.bytes_decoded,
                               work.deletion_ownership.profile_contexts_inspected,
                               work.deletion_ownership.profile_events_inspected,
                               work.deletion_ownership.context_bytes_inspected,
                               work.authored_edit.allocation_calls, attempts);
                    if (c == 4 && trivia == 0)
                    {
                        for (size_t fail = 1; fail <= attempts; ++fail)
                        {
                            test_allocator_state failing = {.fail_on_attempt = fail};
                            plan = NULL;
                            disposition = LITRYN_AUTHORED_EDIT_PREPARED;
                            CHECK(litryn_editor_action_plan_create(
                                      test_allocator_make(&failing), &request, &plan, &disposition,
                                      &capability, &edit_capability, &resolution,
                                      NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
                                  plan == NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                                  failing.live_count == 0);
                        }
                        action_fixture other;
                        CHECK(fixture_build(&other, source, strlen(source)));
                        request.source = other.source;
                        CHECK(litryn_editor_action_plan_create(
                                  litryn_allocator_system(), &request, &plan, &disposition,
                                  &capability, &edit_capability, &resolution, NULL) != LITRYN_OK);
                        request.source = f.source;
                        ++request.expected_revision;
                        CHECK(litryn_editor_action_plan_create(
                                  litryn_allocator_system(), &request, &plan, &disposition,
                                  &capability, &edit_capability, &resolution, NULL) != LITRYN_OK);
                        fixture_destroy(&other);
                    }
                    fixture_destroy(&f);
                }

    const struct
    {
        const char *source;
        size_t run, offset;
        bool backward;
    } barriers[] = {
        {"\\thing{}\n\n\\strong{Hello}", 0, 0, true},
        {"\\strong{Hello}\n\n\\thing{}", 0, 5, false},
        {"-- comment\n\n\\strong{Hello}", 0, 0, true},
        {"\\strong{Hello}\n\n-- comment", 0, 5, false},
        {"\\ext(base)\n\n\\strong{Hello}", 0, 0, true},
        {"\\blankline{}\n\n-- comment\n\n\\strong{Hello}", 0, 0, true},
        {"\\strong{Hello}\n\n-- comment\n\n\\blankline{}", 0, 5, false},
        {"\\strong{Hello}\xff", 0, 0, true},
    };

    for (size_t i = 0; i < COUNT(barriers); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, barriers[i].source, strlen(barriers[i].source)));
        litryn_editor_action_request request =
            insert_request(&f,
                           (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, barriers[i].run,
                                                         barriers[i].offset},
                           NULL, 0);
        request.kind = barriers[i].backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                            : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability edit_capability;
        litryn_editor_action_resolution resolution;
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                               &disposition, &capability, &edit_capability,
                                               &resolution, NULL) == LITRYN_OK);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              capability != LITRYN_EDITOR_ACTION_CAPABLE && litryn_source_revision(f.source) == 1 &&
              source_equals(&f, barriers[i].source, strlen(barriers[i].source)));
        fixture_destroy(&f);
    }
    return true;
}
