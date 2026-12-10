/* Complete mixed-owner clearing uses independent displayed/source endpoints.
 * These are structural envelopes, never a general same-Text source selection. */
static bool mixed_paragraph_clear_cases(void)
{
    const struct
    {
        const char *source, *display, *after;
        size_t last_run, last_offset, first_source, last_source, start, removed;
    } cases[] = {
        {"e\\strong{\xcc\x81}", "e\xcc\x81", "\\blankline{}", 1, 2, 0, 11, 0, 12},
        {"A\\emph{😀}B", "A😀B", "\\blankline{}", 2, 1, 0, 13, 0, 13},
        {"A   \\strong{B}", "A B", "\\blankline{}", 2, 1, 0, 13, 0, 14},
        {"A\\space{}\\strong{B}\\newline{}C", "A B\nC", "\\blankline{}", 4, 1, 0, 30, 0, 30},
        {"a\\strong{ }b", "a b", "\\blankline{}", 2, 1, 0, 12, 0, 12},
        {"a\\strong{b}c", "abc", "\\blankline{}", 2, 1, 0, 12, 0, 12},
        {"A\\strong{B}C", "ABC", "\\blankline{}", 2, 1, 0, 12, 0, 12},
        {"Hello \\strong{world}", "Hello world", "\\blankline{}", 1, 5, 0, 19, 0, 20},
        {"A \\strong{bold} and \\emph{em} text", "A bold and em text", "\\blankline{}", 4, 5, 0, 34,
         0, 34},
        {"\\strong{A \\emph{nested} B}", "A nested B", "\\blankline{}", 2, 2, 8, 25, 0, 26},
        {"A\\space{}\\strong{B}", "A B", "\\blankline{}", 2, 1, 0, 18, 0, 19},
        {"A\\newline{}\\strong{B}", "A\nB", "\\blankline{}", 2, 1, 0, 20, 0, 21},
        {"  \\strong{Hello} \\emph{world}   ", "Hello world", "  \\blankline{}   ", 2, 5, 10, 28, 2,
         27},
    };

    const char *endings[] = {"", "\n", "\r\n", "\r"};
    for (size_t c = 0; c < COUNT(cases); ++c)
        for (size_t body = 0; body < 2; ++body)
            for (size_t ending = 0; ending < COUNT(endings); ++ending)
                for (size_t persistent = 0; persistent < 2; ++persistent)
                {
                    char before[256];
                    char after[256];
                    const char *open = body ? "\\document\n" : "";
                    const char *close = body ? "" : "";
                    const size_t base = strlen(open) + strlen(endings[ending]);
                    snprintf(before, sizeof(before), "%s%s%s%s%s", open, endings[ending],
                             cases[c].source, endings[ending], close);
                    snprintf(after, sizeof(after), "%s%s%s%s%s", open, endings[ending],
                             cases[c].after, endings[ending], close);
                    action_fixture f;
                    CHECK(fixture_build(&f, before, strlen(before)));
                    if (persistent)
                    {
                        const litryn_editor_view_request view_request = {
                            f.source, f.syntax, f.authored, {SOURCE_ID}, 1, strlen(before)};
                        litryn_editor_view *view = NULL;
                        litryn_editor_view_preparation_measurement preparation;
                        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(),
                                                                    f.view, &view_request, &view,
                                                                    &preparation) == LITRYN_OK);
                        CHECK(preparation.disposition == LITRYN_EDITOR_VIEW_PREPARED);
                        litryn_editor_view_destroy(f.view);
                        f.view = view;
                    }
                    char display[128] = {0};
                    size_t count = 0;
                    for (size_t i = 0; i < litryn_editor_view_run_count(f.view); ++i)
                    {
                        size_t length;
                        CHECK(litryn_editor_view_copy_run_text(
                                  f.view, i, f.source, (litryn_source_id){SOURCE_ID}, 1,
                                  strlen(before), (unsigned char *)display + count,
                                  sizeof(display) - count, &length, NULL) == LITRYN_OK);
                        count += length;
                    }
                    CHECK(count == strlen(cases[c].display) &&
                          memcmp(display, cases[c].display, count) == 0);
                    const litryn_editor_range_action_request request =
                        deletion_range_request(&f, 0, 0, cases[c].last_run, cases[c].last_offset);
                    litryn_editor_selection_range range;
                    litryn_editor_selection_disposition mapped;
                    CHECK(litryn_editor_selection_resolve_display(
                              f.view, f.authored, f.source, (litryn_source_id){SOURCE_ID}, 1,
                              strlen(before), request.visual, &mapped, &range, NULL) == LITRYN_OK &&
                          mapped == LITRYN_EDITOR_SELECTION_MAPPED);
                    litryn_editor_paragraph_clear_selection complete;
                    CHECK(litryn_editor_paragraph_clear_resolve_display(
                              f.view, f.authored, f.source, (litryn_source_id){SOURCE_ID}, 1,
                              strlen(before), request.visual, &mapped, &complete,
                              NULL) == LITRYN_OK &&
                          mapped == LITRYN_EDITOR_SELECTION_MAPPED);
                    CHECK(complete.endpoints[0].source.position == base + cases[c].first_source &&
                          complete.endpoints[1].source.position == base + cases[c].last_source);
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    litryn_authored_edit_capability capability;
                    litryn_editor_range_action_measurement work;
                    CHECK(litryn_editor_range_action_plan_create(
                              litryn_allocator_system(), &request, &plan, &disposition, &capability,
                              &range, &work) == LITRYN_OK);
                    if (disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                        fprintf(stderr, "mixed clear case=%zu body=%zu ending=%zu capability=%d\n",
                                c, body, ending, capability);
                    CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                    const expected_edit edit = {base + cases[c].start, cases[c].removed,
                                                "\\blankline{}", 12};
                    CHECK(expect_edits(plan, &edit, 1));
                    litryn_authored_edit_post_selection post;
                    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                          post.kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE &&
                          post.start == base + cases[c].start &&
                          post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                          post.length == 0);
                    CHECK(work.deletion.original.scalars_emitted != 0 &&
                          work.deletion.text_buffer_bytes_copied == 0);
                    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
                    CHECK(apply_roundtrip(
                        &f, plan, after, strlen(after),
                        (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0}, NULL,
                        NULL, NULL));
                    CHECK(litryn_source_revision(f.source) == 2 &&
                          litryn_editor_view_block_count(f.view) == 1);
                    litryn_editor_view_block block;
                    CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK &&
                          block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE &&
                          block.run_count == 0 && block.empty_insertion.start == post.start);
                    litryn_authored_text_edit_plan_destroy(plan);
                    fixture_destroy(&f);
                }
    return true;
}

static bool mixed_paragraph_clear_refusals(void)
{
    const char *cases[] = {
        "a\\strong{b\n-- [keep] \nc}d",
        "a\n-- [keep] \n\\strong{b}",
        "a\\strong{\n-- [keep] \nb}c",
        "a\\strong{b}\n-- [keep] \nc",
        "a\\space(\n-- [kee]\n)\\strong{b}",
        "a\\newline(\n-- [kee]\n)\\strong{b}",
        "a\\format{b}c",
        "a\\strong{b",
        "a\\strong(size: 2){b}c",
        "a\\unknown{b}c",
        "\\call{xx}",
        "a\\lua{b}c",
        "A\n\n\\call{xx}\n\nB",
        "a\\strong{}b",
        "a\\strong{b}c\xff",
    };
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i], strlen(cases[i])));
        const size_t runs = litryn_editor_view_run_count(f.view);
        if (runs != 0)
        {
            litryn_editor_view_run last;
            CHECK(litryn_editor_view_run_at(f.view, runs - 1, &last) == LITRYN_OK);
            const size_t width =
                last.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES
                    ? last.fragment.origin.length - last.suppressed_prefix - last.suppressed_suffix
                    : 1;
            litryn_editor_range_action_request request =
                deletion_range_request(&f, 0, 0, runs - 1, width);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         NULL) == LITRYN_OK);
            if (disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
                fprintf(stderr, "mixed clear refusal %zu accepted\n", i);
            CHECK(disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL);
        }
        CHECK(source_equals(&f, cases[i], strlen(cases[i])) &&
              litryn_source_revision(f.source) == 1);
        fixture_destroy(&f);
    }
    /* The operation-specific stage independently checks source-linked edges.
     * Hidden whitespace interiors, another Paragraph, and incorrect affinity do
     * not acquire a plan even when a caller bypasses displayed endpoint mapping. */
    const char *before = "  a\\strong{b}c   \n\nTail";
    action_fixture f;
    CHECK(fixture_build(&f, before, strlen(before)));
    const litryn_editor_range_action_request action = deletion_range_request(&f, 0, 0, 2, 1);
    litryn_editor_paragraph_clear_selection selected;
    litryn_editor_selection_disposition mapped;
    CHECK(litryn_editor_paragraph_clear_resolve_display(
              f.view, f.authored, f.source, (litryn_source_id){SOURCE_ID}, 1, strlen(before),
              action.visual, &mapped, &selected, NULL) == LITRYN_OK &&
          mapped == LITRYN_EDITOR_SELECTION_MAPPED);
    for (size_t variant = 0; variant < 6; ++variant)
    {
        litryn_authored_paragraph_clear_request request = {
            f.source,
            f.syntax,
            f.authored,
            {SOURCE_ID},
            1,
            strlen(before),
            selected.paragraph,
            {selected.endpoints[0].source, selected.endpoints[1].source}};
        if (variant == 0)
            request.endpoints[0].position = 1;
        if (variant == 1)
            ++request.endpoints[1].position;
        if (variant == 2)
            request.endpoints[0].affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        if (variant == 3)
            ++request.endpoints[1].revision;
        if (variant == 4)
            ++request.endpoints[1].source_id.value;
        if (variant == 5)
        {
            litryn_editor_view_block block;
            CHECK(litryn_editor_view_block_at(f.view, 1, &block) == LITRYN_OK);
            request.paragraph = block.owner;
        }
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_result status = litryn_authored_paragraph_clear_all_stage(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, NULL);
        CHECK(plan == NULL &&
              (status == LITRYN_ERROR_INVALID_ARGUMENT ||
               (status == LITRYN_OK && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)));
    }
    action_fixture other;
    CHECK(fixture_build(&other, before, strlen(before)));
    for (size_t bad = 0; bad < 5; ++bad)
    {
        litryn_editor_range_action_request request = action;
        if (bad == 0)
            request.source = other.source;
        if (bad == 1)
            request.view = other.view;
        if (bad == 2)
            request.result = other.authored;
        if (bad == 3)
            ++request.expected_revision;
        if (bad == 4)
            ++request.source_id.value;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        litryn_editor_selection_range range;
        litryn_editor_selection_range saved;
        memset(&range, 0x35, sizeof(range));
        memcpy(&saved, &range, sizeof(range));
        litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, NULL);
        CHECK(
            (status == LITRYN_ERROR_INVALID_ARGUMENT || status == LITRYN_ERROR_REVISION_MISMATCH) &&
            plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
            disposition == LITRYN_AUTHORED_EDIT_NOOP &&
            capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
            memcmp(&range, &saved, sizeof(range)) == 0);
    }
    fixture_destroy(&other);
    {
        litryn_editor_range_action_request request = action;
        request.operation = LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
        request.as.replace_literal.bytes = "X";
        request.as.replace_literal.length = 1;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
        litryn_authored_text_edit_plan_destroy(plan);
    }
    fixture_destroy(&f);
    return true;
}

static bool mixed_paragraph_clear_work(bool full)
{
    const struct
    {
        size_t owners, leaves, depth;
    } cases[] = {{0, 2, 1},   {100, 2, 1}, {1000, 2, 1}, {0, 32, 1},
                 {0, 256, 1}, {0, 2, 8},   {0, 2, 16}};

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        const size_t owners = cases[c].owners;
        const size_t leaves = cases[c].leaves;
        const size_t depth = cases[c].depth;
        if (!full && c != 0)
            continue;
        const size_t length = owners * 7 + leaves * (9 * depth + 1) + 2;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        size_t at = 0;
        for (size_t i = 0; i < owners; ++i)
        {
            memcpy(bytes + at, "Other\n\n", 7);
            at += 7;
        }
        bytes[at++] = 'a';
        for (size_t i = 0; i < leaves; ++i)
        {
            for (size_t j = 0; j < depth; ++j)
            {
                memcpy(bytes + at, "\\strong{", 8);
                at += 8;
            }
            bytes[at++] = 'x';
            for (size_t j = 0; j < depth; ++j)
                bytes[at++] = '}';
        }
        bytes[at++] = 'b';
        CHECK(at == length);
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
                      preparation.disposition == LITRYN_EDITOR_VIEW_PREPARED);
                litryn_editor_view_destroy(f.view);
                f.view = prepared;
            }
            const litryn_editor_range_action_request request =
                deletion_range_request(&f, owners, 0, owners + leaves + 1, 1);
            litryn_editor_range_action_measurement work;
            const clock_t started = clock();
            const size_t samples = full ? 16 : 1;
            for (size_t sample = 0; sample < samples; ++sample)
            {
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                memset(&range, 0x43, sizeof(range));
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK &&
                      plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                      range.endpoints[0].target.index == owners &&
                      range.endpoints[1].target.index == owners + leaves + 1);
                const expected_edit edit = {owners * 7, length - owners * 7, "\\blankline{}", 12};
                CHECK(expect_edits(plan, &edit, 1));
                litryn_authored_text_edit_plan_destroy(plan);
            }
            const double micros =
                (double)(clock() - started) * 1000000.0 / CLOCKS_PER_SEC / (double)samples;
            CHECK(work.deletion.original.scalars_emitted == leaves + 2 &&
                  work.deletion.surviving.scalars_emitted == 0 &&
                  work.deletion.text_buffer_bytes_copied == 0 &&
                  work.deletion.allocation_calls == 0);
            const size_t events = work.authored_edit.profile_events_inspected +
                                  work.deletion_ownership.profile_events_inspected;
            const size_t records = work.authored_edit.authored_records_inspected +
                                   work.deletion_ownership.authored_records_inspected;
            CHECK(events <= 64 + leaves * (32 * depth + 16) &&
                  records <= 64 + leaves * (32 * depth + 16));
            CHECK(work.complete_selection.extent.run_records_probed == 2 &&
                  work.complete_selection.extent.block_records_probed == 1 &&
                  work.complete_selection.extent.caret_maps_built == 0);
            printf("complete clear persistent=%zu unrelated=%zu leaves=%zu depth=%zu events=%zu "
                   "records=%zu "
                   "profile_allocations=%zu source_copied=%zu unicode=%zu endpoint_dirs=%zu "
                   "endpoint_pages=%zu plan_us=%.3f\n",
                   persistent, owners, leaves, depth, events, records,
                   work.authored_edit.profile_allocation_calls +
                       work.deletion_ownership.profile_allocation_calls,
                   work.authored_edit.source_bytes_copied +
                       work.deletion_ownership.source_bytes_copied,
                   work.deletion.original.scalars_emitted,
                   work.complete_selection.extent.query.record_directory_nodes +
                       work.complete_selection.endpoints[0].query.record_directory_nodes +
                       work.complete_selection.endpoints[1].query.record_directory_nodes,
                   work.complete_selection.extent.query.record_page_owners +
                       work.complete_selection.endpoints[0].query.record_page_owners +
                       work.complete_selection.endpoints[1].query.record_page_owners,
                   micros);
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}
