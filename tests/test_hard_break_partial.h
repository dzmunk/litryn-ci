/* Independent source and projected-boundary witnesses for retained forced lines. */
static bool hard_break_partial_cases(void)
{
    const struct
    {
        const char *before, *after, *payload, *display;
        size_t start, length, run, offset, post, post_run, post_offset;
        bool prefix;
    } cases[] = {
        {"a   \\newline{}   b", "   \\newline{}   b", "", "\nb", 0, 1, 0, 0, 3, 0, 0, false},
        {"a   \\newline{}   b", "a   \\newline{}   ", "", "a\n", 17, 1, 2, 0, 14, 1, 1, true},
        {"a\\newline{}   X   \\newline{}b", "a\\newline{}      \\newline{}b", "", "a\n\nb", 14, 1,
         2, 0, 17, 1, 1, true},
        {"ab   \\newline{}   cd", "a   \\newline{}   cd", "", "a\ncd", 1, 1, 0, 1, 1, 0, 1, true},
        {"ab   \\newline{}   cd", "ab   \\newline{}   d", "", "ab\nd", 18, 1, 2, 0, 18, 1, 1, true},
        {"a   \\newline{}   b", "XY   \\newline{}   b", "XY", "XY\nb", 0, 1, 0, 0, 2, 0, 2, true},
        {"a   \\newline{}   b", "a   \\newline{}   XY", "XY", "a\nXY", 17, 1, 2, 0, 19, 2, 2, true},
    };

    bool prepared = true;
    for (size_t c = 0; c < COUNT(cases); ++c)
        for (size_t body = 0; body < 2; ++body)
            for (size_t neighbors = 0; neighbors < 2; ++neighbors)
                for (size_t route = 0; route < (cases[c].payload[0] ? 2u : 4u); ++route)
                {
                    char before[128];
                    char after[128];
                    const size_t base = (body ? 10u : 0u) + (neighbors ? 3u : 0u);
                    snprintf(before, sizeof(before), "%s%s%s%s%s", body ? "\\document\n" : "",
                             neighbors ? "A\n\n" : "", cases[c].before, neighbors ? "\n\nB" : "",
                             body ? "" : "");
                    snprintf(after, sizeof(after), "%s%s%s%s%s", body ? "\\document\n" : "",
                             neighbors ? "A\n\n" : "", cases[c].after, neighbors ? "\n\nB" : "",
                             body ? "" : "");
                    action_fixture f;
                    CHECK(fixture_build(&f, before, strlen(before)));
                    litryn_editor_view_run run;
                    CHECK(litryn_editor_view_run_at(f.view, (cases[c].run + neighbors), &run) ==
                          LITRYN_OK);
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    litryn_authored_edit_capability capability;
                    if (route == 0)
                    {
                        const litryn_authored_text_edit_request request = {
                            .source = f.source,
                            .syntax = f.syntax,
                            .result = f.authored,
                            .source_id = {SOURCE_ID},
                            .expected_revision = 1,
                            .expected_length = strlen(before),
                            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                            .target = run.text,
                            .selection = {base + cases[c].start, cases[c].length,
                                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                            .replacement = cases[c].payload,
                            .replacement_length = strlen(cases[c].payload)};
                        CHECK(litryn_authored_text_edit_plan_create(
                                  litryn_allocator_system(), &request, &plan, &disposition,
                                  &capability, NULL) == LITRYN_OK);
                    }
                    else if (route == 1)
                    {
                        litryn_editor_range_action_request request =
                            deletion_range_request(&f, (cases[c].run + neighbors), cases[c].offset,
                                                   (cases[c].run + neighbors), cases[c].offset + 1);
                        if (cases[c].payload[0])
                        {
                            request.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
                            request.as.replace_literal.bytes = cases[c].payload;
                            request.as.replace_literal.length = strlen(cases[c].payload);
                        }
                        litryn_editor_selection_range range;
                        CHECK(litryn_editor_range_action_plan_create(
                                  litryn_allocator_system(), &request, &plan, &disposition,
                                  &capability, &range, NULL) == LITRYN_OK);
                    }
                    else
                    {
                        litryn_editor_action_request request =
                            insert_request(&f,
                                           (litryn_editor_visual_target){
                                               LITRYN_EDITOR_VISUAL_RUN, (cases[c].run + neighbors),
                                               cases[c].offset + (route == 2 ? 1u : 0u)},
                                           NULL, 0);
                        request.kind = route == 2 ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                                  : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                        litryn_editor_action_capability action_capability;
                        litryn_editor_action_resolution resolution;
                        CHECK(litryn_editor_action_plan_create(
                                  litryn_allocator_system(), &request, &plan, &disposition,
                                  &action_capability, &capability, &resolution, NULL) == LITRYN_OK);
                    }
                    if (disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                    {
                        fprintf(stderr,
                                "partial break case=%zu body=%zu route=%zu disposition=%d "
                                "capability=%d\n",
                                c, body, route, (int)disposition, (int)capability);
                        prepared = false;
                    }
                    else
                    {
                        CHECK(expect_edits(plan,
                                           &(expected_edit){base + cases[c].start, cases[c].length,
                                                            cases[c].payload,
                                                            strlen(cases[c].payload)},
                                           1));
                        litryn_authored_edit_caret post;
                        CHECK(apply_roundtrip(
                            &f, plan, after, strlen(after),
                            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                          (cases[c].post_run + neighbors),
                                                          cases[c].post_offset},
                            &post, NULL, NULL));
                        CHECK(post.position == base + cases[c].post &&
                              (route == 0 ||
                               post.affinity == (cases[c].prefix
                                                     ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                     : LITRYN_AUTHORED_EDIT_BEFORE_NEXT)) &&
                              block_text_equals(&f, neighbors, cases[c].display) &&
                              litryn_editor_view_block_count(f.view) == (neighbors ? 3u : 1u));
                        /* Exact retained command origins, independent of coverage lookup. */
                        const size_t first_origins[] = {3, 4, 1, 4, 5, 5, 4};
                        size_t breaks = 0;
                        for (size_t r = 0; r < litryn_editor_view_run_count(f.view); ++r)
                        {
                            litryn_editor_view_run current;
                            CHECK(litryn_editor_view_run_at(f.view, r, &current) == LITRYN_OK);
                            if (current.fragment.kind != LITRYN_AUTHORED_TEXT_HARD_BREAK)
                                continue;
                            CHECK(current.fragment.value == '\n' &&
                                  current.fragment.origin.start ==
                                      base + (breaks == 0 ? first_origins[c] : 17u) &&
                                  current.fragment.origin.length == 10);
                            ++breaks;
                        }
                        CHECK(breaks == (c == 2 ? 2u : 1u) &&
                              litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
                    }
                    litryn_authored_text_edit_plan_destroy(plan);
                    fixture_destroy(&f);
                }
    CHECK(prepared);
    return true;
}

static bool hard_break_partial_spelling(void)
{
    const struct
    {
        const char *before, *payload, *after, *display, *insert;
        size_t run, start, end, edit_start, removed, post, post_run, post_offset;
    } cases[] = {
        {"a   \\newline{}   b", " XY ", "\\space{}XY\\space{}   \\newline{}   b", " XY \nb",
         "\\space{}XY\\space{}", 0, 0, 1, 0, 1, 18, 2, 1},
        {"a   \\newline{}   b", " XY ", "a   \\newline{}   \\space{}XY\\space{}", "a\n XY ",
         "\\space{}XY\\space{}", 2, 0, 1, 17, 1, 35, 4, 1},
        {"a\\newline{}   X   \\newline{}b", " ", "a\\newline{}   \\space{}   \\newline{}b",
         "a\n \nb", "\\space{}", 2, 0, 1, 14, 1, 22, 2, 1},
        {"a X   \\newline{}b", "", "a\\space{}   \\newline{}b", "a \nb", "\\space{}", 0, 2, 3, 1, 2,
         9, 1, 1},
        {"a\\newline{}   X b", "", "a\\newline{}   \\space{}b", "a\n b", "\\space{}", 2, 0, 1, 14,
         2, 14, 1, 1},
        {"a\\space{}X   \\newline{}b", "", "a\\space{}   \\newline{}b", "a \nb", "", 2, 0, 1, 9, 1,
         9, 1, 1},
        {"a\\newline{}   X\\space{}b", "", "a\\newline{}   \\space{}b", "a\n b", "", 2, 0, 1, 14, 1,
         14, 1, 1},
        {"a   \\newline{}   b", "\\newline()", "a   \\newline{}   \\\\newline()", "a\n\\newline()",
         "\\\\newline()", 2, 0, 1, 17, 1, 28, 3, 9},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[c].before, strlen(cases[c].before)));
        litryn_editor_range_action_request request =
            replacement_request(&f, cases[c].run, cases[c].start, cases[c].end, cases[c].payload);
        if (!cases[c].payload[0])
            request.operation = LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              plan);
        if (!expect_edits(plan,
                          &(expected_edit){cases[c].edit_start, cases[c].removed, cases[c].insert,
                                           strlen(cases[c].insert)},
                          1))
        {
            fprintf(stderr, "partial spelling footprint %zu\n", c);
            return false;
        }
        litryn_authored_edit_caret post;
        if (!apply_roundtrip(&f, plan, cases[c].after, strlen(cases[c].after),
                             (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                           cases[c].post_run, cases[c].post_offset},
                             &post, NULL, NULL))
        {
            fprintf(stderr, "partial spelling roundtrip %zu\n", c);
            return false;
        }
        CHECK(post.position == cases[c].post &&
              post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
              block_text_equals(&f, 0, cases[c].display));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool hard_break_partial_refusals(void)
{
    const char *sources[] = {"a\\newline{}\nX\n\\newline{}b", "a\\newline{}\r\nX\r\n\\newline{}b",
                             "a\\newline{}\rX\r\\newline{}b", "a\n\\newline{}b",
                             "a\\newline{}\nX   \\newline{}b"};
    for (size_t i = 0; i < COUNT(sources); ++i)
        for (size_t replacement = 0; replacement < 2; ++replacement)
        {
            action_fixture f;
            CHECK(fixture_build(&f, sources[i], strlen(sources[i])));
            const size_t run = i == 3 ? 0 : 2;
            litryn_editor_range_action_request request = replacement_request(&f, run, 0, 1, "Y");
            if (!replacement)
                request.operation = LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         NULL) == LITRYN_OK &&
                  !plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                  source_equals(&f, sources[i], strlen(sources[i])) &&
                  litryn_source_revision(f.source) == 1);
            fixture_destroy(&f);
        }
    return true;
}

static bool hard_break_partial_unicode(void)
{
    const char *cases[] = {"é",   "e\xcc\x81", "👩‍💻",
                           "\\!", "\\space{}", "\\space{}\xcc\x81"};

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        char before[128];
        snprintf(before, sizeof(before), "%s   \\newline{}   b", cases[c]);
        action_fixture f;
        CHECK(fixture_build(&f, before, strlen(before)));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(expect_edits(plan, &(expected_edit){0, strlen(cases[c]), "", 0}, 1));
        litryn_authored_edit_caret post;
        CHECK(apply_roundtrip(&f, plan, "   \\newline{}   b", 17,
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0}, &post,
                              NULL, NULL) &&
              post.position == 3 && post.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    const char *invalid[] = {"e\xcc\x81   \\newline{}b", "a   \\newline{}b\xff",
                             "\\space(\n-- [kee]\n thin)   \\newline{}b"};
    for (size_t c = 0; c < COUNT(invalid); ++c)
    {
        action_fixture f;
        CHECK(fixture_build(&f, invalid[c], strlen(invalid[c])));
        litryn_editor_range_action_request request = deletion_range_request(&f, 0, 0, 0, 1);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              !plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        fixture_destroy(&f);
    }
    /* Visual replacement now requires complete grapheme endpoints too. The source
     * planner remains scalar/atom based; no delete-only survivor seam is used. */
    action_fixture f;
    CHECK(fixture_build(&f, "e\xcc\x81   \\newline{}b", 17));
    litryn_editor_range_action_request request = replacement_request(&f, 0, 1, 3, "X");
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_selection_range range;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                 &disposition, &capability, &range,
                                                 NULL) == LITRYN_OK &&
          !plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          source_equals(&f, "e\xcc\x81   \\newline{}b", 17));
    fixture_destroy(&f);
    return true;
}

static bool hard_break_partial_storage(void)
{
    const char *source = "a\\newline{}   X   \\newline{}b";
    const char *after = "a\\newline{}      \\newline{}b";
    for (size_t split = 0; split <= strlen(source); ++split)
    {
        action_fixture f;
        CHECK(fixture_build(&f, source, strlen(source)));
        const litryn_source_edit add = {split, 0, "z", 1};
        const litryn_source_edit remove = {split, 1, NULL, 0};
        CHECK(litryn_source_apply(f.source, 1, &add, 1) == LITRYN_OK &&
              litryn_source_apply(f.source, 2, &remove, 1) == LITRYN_OK && replacement_rebuild(&f));
        if (split % 2 == 0)
            CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 2, 1}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        if (split == 0)
            CHECK(sweep_action_allocations(request));
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        if (split % 2 == 0)
        {
            litryn_authored_edit_caret post;
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1},
                                  &post, NULL, NULL) &&
                  post.position == 17);
        }
        else
        {
            litryn_source *retained = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            char bytes[64];
            CHECK(litryn_authored_text_edit_plan_apply(plan, retained, &changed) == LITRYN_OK &&
                  changed &&
                  litryn_source_copy(retained, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                  memcmp(bytes, after, strlen(after)) == 0);
            litryn_source_destroy(retained);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    action_fixture f;
    action_fixture frozen;
    CHECK(fixture_build(&f, source, strlen(source)) &&
          fixture_build_flat(&frozen, source, strlen(source)));
    litryn_editor_action_request request =
        insert_request(&f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 2, 1}, NULL, 0);
    request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, NULL) &&
          immutable_transition(&f, &frozen, plan, after));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&frozen);
    fixture_destroy(&f);
    /* A replacement plan owns the encoded caller payload across frontend loss. */
    CHECK(fixture_build(&f, source, strlen(source)));
    char payload[] = "XY";
    litryn_editor_range_action_request replacement = replacement_request(&f, 2, 0, 1, payload);
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_selection_range range;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &replacement, &plan,
                                                 &disposition, &capability, &range,
                                                 NULL) == LITRYN_OK &&
          plan);
    memset(payload, 'z', 2);
    litryn_source *retained = f.source;
    f.source = NULL;
    fixture_destroy(&f);
    bool changed;
    char bytes[64];
    after = "a\\newline{}   XY   \\newline{}b";
    CHECK(litryn_source_compact(retained, 1) == LITRYN_OK &&
          litryn_authored_text_edit_plan_apply(plan, retained, &changed) == LITRYN_OK && changed &&
          litryn_source_copy(retained, 2, 0, strlen(after), bytes) == LITRYN_OK &&
          memcmp(bytes, after, strlen(after)) == 0);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(retained);
    return true;
}

static bool hard_break_partial_work(bool full)
{
    const struct
    {
        size_t owners, width;
    } cases[] = {{0, 1}, {10, 1}, {1000, 1}, {0, 16}, {0, 4096}, {0, 65536}};

    for (size_t c = 0; c < (full ? COUNT(cases) : 4u); ++c)
    {
        const size_t owners = cases[c].owners;
        const size_t width = cases[c].width;
        const size_t length = owners * 7 + 23 + 2 * width;
        if (!full && owners > 10)
            continue;
        char *source = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
        for (size_t i = 0; i < owners; ++i)
            memcpy(source + i * 7, "Other\n\n", 7);
        size_t at = owners * 7;
        memcpy(source + at, "a\\newline{}", 11);
        at += 11;
        memset(source + at, ' ', width);
        at += width;
        source[at++] = 'X';
        memset(source + at, ' ', width);
        at += width;
        memcpy(source + at, "\\newline{}b", 11);
        for (size_t persistent = 0; persistent < 2; ++persistent)
        {
            action_fixture f;
            CHECK(fixture_build(&f, source, length));
            if (persistent)
            {
                const litryn_editor_view_request current = {f.source,    f.syntax, f.authored,
                                                            {SOURCE_ID}, 1,        length};
                litryn_editor_view *prepared = NULL;
                litryn_editor_view_preparation_measurement work;
                CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view,
                                                            &current, &prepared,
                                                            &work) == LITRYN_OK);
                litryn_editor_view_destroy(f.view);
                f.view = prepared;
            }
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, owners + 2, 1}, NULL,
                0);
            request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            litryn_authored_edit_caret post;
            CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK &&
                  post.position == owners * 7 + 11 + 2 * width && work.caret_maps_built == 0 &&
                  work.authored_edit.authored_records_inspected < 32 &&
                  work.authored_edit.result_boundary_bytes_inspected == 2 * width + 2 &&
                  work.authored_edit.result_boundary_fragments_inspected <= 21 &&
                  work.deletion.allocation_calls == 0);
            printf("partial break persistent=%zu owners=%zu width=%zu boundary_bytes=%zu "
                   "boundary_fragments=%zu original_scalars=%zu survivor_scalars=%zu "
                   "source_copied=%zu inspected=%zu allocations=%zu dirs=%zu pages=%zu\n",
                   persistent, owners, width, work.authored_edit.result_boundary_bytes_inspected,
                   work.authored_edit.result_boundary_fragments_inspected,
                   work.deletion.original.scalars_emitted, work.deletion.surviving.scalars_emitted,
                   work.authored_edit.source_bytes_copied,
                   work.authored_edit.context_bytes_inspected, work.authored_edit.allocation_calls,
                   work.caret_query.record_directory_nodes, work.caret_query.record_page_owners);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), source, length, 1);
    }
    return true;
}

static bool hard_break_partial_mixed_range(void)
{
    for (size_t full = 0; full < 2; ++full)
        for (size_t replacement = 0; replacement < (full ? 1u : 2u); ++replacement)
        {
            const char *before =
                full ? "a   \\newline{}   b" : "a   \\newline{}   b   \\newline{}c";
            const char *after = full          ? "\\blankline{}"
                                : replacement ? "XY   \\newline{}c"
                                              : "   \\newline{}c";
            const char *payload = full ? "\\blankline{}" : replacement ? "XY" : "";
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_range_action_request request = deletion_range_request(&f, 0, 0, 2, 1);
            if (replacement)
            {
                request.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
                request.as.replace_literal.bytes = "XY";
                request.as.replace_literal.length = 2;
            }
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         NULL) == LITRYN_OK &&
                  plan);
            CHECK(expect_edits(plan, &(expected_edit){0, 18, payload, strlen(payload)}, 1));
            litryn_authored_edit_caret post;
            CHECK(apply_roundtrip(
                      &f, plan, after, strlen(after),
                      (litryn_editor_visual_target){full ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                         : LITRYN_EDITOR_VISUAL_RUN,
                                                    0, replacement ? 2u : 0u},
                      &post, NULL, NULL) &&
                  post.position == (full          ? 0u
                                    : replacement ? 2u
                                                  : 3u));
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    return true;
}
