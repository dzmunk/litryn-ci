/* Independent coordinates: source atoms are not display-length source ranges. */
static bool text_fragment_ranges(void)
{
    static const struct
    {
        const char *source;
        size_t first, start, last, end, source_start, source_end;
        bool supported;
    } rows[] = {
        {"a\\space{}\\space{}b", 1, 0, 2, 1, 1, 17, true},
        {"a\\space{}\\space{}b", 2, 0, 2, 1, 9, 17, true},
        {"a\\space{}\\space{}b", 0, 1, 3, 0, 1, 17, true},
        {"ab\\space{}\\space{}cd", 0, 1, 3, 1, 1, 19, true},
        {"ab\\*cd\r\nef", 0, 1, 4, 1, 1, 9, true},
        {"ab\\*cd\nef", 1, 0, 3, 1, 2, 7, true},
        {"ab\\*cd\ref", 0, 1, 4, 1, 1, 8, true},
        {"a\\space{}b", 1, 0, 1, 1, 1, 9, true},
        {"\\strong{a\\space{}b}", 0, 0, 2, 1, 8, 18, true},
        {"\\emph{ab}\\emph{cd}", 0, 0, 1, 1, 6, 16, true},
        {"a\\emph{b}c", 0, 0, 2, 1, 0, 10, true},
        {"a\n\nb", 0, 0, 1, 1, 0, 4, true},
        {"a\n\n\\unknown{hidden}\n\nb", 0, 0, 1, 1, 0, 22, true},
        {"a\\space{}bc\xff", 0, 0, 2, 1, 0, 0, false},
        {"a\\space{}b\xff\\space{}c", 0, 0, 4, 1, 0, 20, true},
        {"a\\space{}é", 1, 0, 2, 1, 0, 0, false},
        {"a\\space{}b", 1, 0, 1, 2, 0, 0, false},
        {"a      b", 1, 0, 1, 1, 1, 7, true},
        {"ab\t \tcd\\space{}ef", 0, 1, 4, 1, 1, 16, true},
        {"a  b\xff", 0, 0, 2, 1, 0, 0, false},
        {"a  b", 1, 0, 1, 2, 0, 0, false},
    };

    for (size_t row = 0; row < COUNT(rows); ++row)
    {
        const size_t length = strlen(rows[row].source);
        caret_fixture f;
        CHECK(fixture_build(&f, rows[row].source, length, true));
        /* Fragment every command/escape/scalar byte before canonical construction. */
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned char byte = (unsigned char)rows[row].source[i] ^ 1u;
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = &byte, .insert_length = 1};
            CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = rows[row].source + i;
            CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) ==
                  LITRYN_OK);
        }
        const litryn_u64 revision = litryn_source_revision(f.source);
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.authored);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, revision) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision) == LITRYN_OK);
        CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                                (litryn_source_id){SOURCE_ID}, &f.authored,
                                                &f.sidecar, NULL) == LITRYN_OK);
        litryn_editor_view *flat = NULL;
        litryn_editor_view *persistent = NULL;
        CHECK(create_view(&f, &flat));
        const litryn_editor_view_request request = {f.source,    f.syntax, f.authored,
                                                    {SOURCE_ID}, revision, length};
        litryn_editor_view_preparation_measurement preparation;
        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), flat, &request,
                                                    &persistent, &preparation) == LITRYN_OK);
        const litryn_editor_view *views[] = {flat, persistent};
        for (size_t v = 0; v < 2; ++v)
        {
            if (views[v] == NULL)
                continue;
            for (size_t compact = 0; compact < 2; ++compact)
            {
                if (compact)
                    CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
                const litryn_editor_visual_range visual = {
                    .start = {LITRYN_EDITOR_VISUAL_RUN, rows[row].first, rows[row].start},
                    .end = {LITRYN_EDITOR_VISUAL_RUN, rows[row].last, rows[row].end}};
                litryn_editor_selection_range range = {.selection = {.length = SIZE_MAX}};
                litryn_editor_selection_disposition disposition;
                litryn_editor_selection_measurement work;
                CHECK(litryn_editor_selection_resolve_display(
                          views[v], f.authored, f.source, (litryn_source_id){SOURCE_ID}, revision,
                          length, visual, &disposition, &range, &work) == LITRYN_OK);
                CHECK(disposition == (rows[row].supported ? LITRYN_EDITOR_SELECTION_MAPPED
                                                          : LITRYN_EDITOR_SELECTION_UNSUPPORTED));
                CHECK(work.extent.caret_maps_built == 0 && work.extent.query.allocation_calls == 0);
                if (!rows[row].supported)
                {
                    CHECK(range.selection.length == SIZE_MAX);
                    continue;
                }
                CHECK(range.selection.start == rows[row].source_start &&
                      range.selection.length == rows[row].source_end - rows[row].source_start &&
                      range.selection.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      range.selection.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                bool same_text;
                CHECK(litryn_editor_selection_same_text(&range, &same_text, &work.extent) ==
                      LITRYN_OK);
                CHECK(same_text == !((row >= 9 && row <= 12) || row == 14));
                litryn_editor_selection_range reverse;
                litryn_editor_selection_reason reason;
                CHECK(litryn_editor_selection_map_range(views[v], f.authored, f.source, length,
                                                        range.selection, &disposition, &reason,
                                                        &reverse, NULL) == LITRYN_OK &&
                      disposition == LITRYN_EDITOR_SELECTION_MAPPED);
                CHECK(reverse.endpoints[0].source.position == rows[row].source_start &&
                      reverse.endpoints[1].source.position == rows[row].source_end);
                /* Each atom interior remains an exact source miss. */
                if (row == 0)
                    for (size_t at = 2; at < 17; ++at)
                    {
                        if (at == 9)
                            continue;
                        litryn_authored_edit_post_selection bad = range.selection;
                        bad.start = at;
                        bad.length = 17 - at;
                        reverse.selection.length = SIZE_MAX;
                        CHECK(litryn_editor_selection_map_range(views[v], f.authored, f.source,
                                                                length, bad, &disposition, &reason,
                                                                &reverse, NULL) == LITRYN_OK &&
                              disposition == LITRYN_EDITOR_SELECTION_UNSUPPORTED &&
                              reverse.selection.length == SIZE_MAX);
                    }
            }
        }
        litryn_editor_view_destroy(persistent);
        litryn_editor_view_destroy(flat);
        fixture_destroy(&f);
    }
    return true;
}

static bool interrupted_text_ranges(void)
{
    caret_fixture f;
    CHECK(fixture_build(&f, "a\\space{}\\space{}b", 18, false));
    test_allocator_state allocation = {0};
    litryn_editor_view *view = NULL;
    const litryn_editor_view_request request = {f.source, f.syntax, f.authored, {SOURCE_ID}, 1, 18};
    CHECK(litryn_editor_view_create(test_allocator_make(&allocation), &request, &view) ==
          LITRYN_OK);
    allocation.fail = true;
    const size_t attempts = allocation.attempts;
    const litryn_editor_visual_range visual = {.start = {LITRYN_EDITOR_VISUAL_RUN, 0, 0},
                                               .end = {LITRYN_EDITOR_VISUAL_RUN, 3, 1}};
    litryn_editor_view_run *runs = view->runs.data;
    const litryn_editor_view_run saved = runs[1];
    for (size_t fault = 0; fault < 5; ++fault)
    {
        runs[1] = saved;
        if (fault == 0)
            ++runs[1].fragment_index;
        if (fault == 1)
            ++runs[1].text.index;
        if (fault == 2)
            ++runs[1].fragment.origin.start;
        if (fault == 3)
            runs[1].fragment.kind = LITRYN_AUTHORED_TEXT_INVALID;
        litryn_editor_selection_range range = {.selection = {.length = SIZE_MAX}};
        litryn_editor_selection_disposition disposition;
        CHECK(litryn_editor_selection_resolve_display(view, f.authored, f.source,
                                                      (litryn_source_id){SOURCE_ID}, 1, 18, visual,
                                                      &disposition, &range, NULL) == LITRYN_OK);
        CHECK(disposition == LITRYN_EDITOR_SELECTION_MAPPED && range.selection.length == 18);
        bool same_text;
        litryn_editor_caret_location_measurement work;
        CHECK(litryn_editor_selection_same_text(&range, &same_text, &work) == LITRYN_OK);
        CHECK(same_text == (fault == 4));
    }
    CHECK(allocation.attempts == attempts);
    litryn_editor_view_destroy(view);
    CHECK(allocation.live_count == 0 && !allocation.metadata_error);
    fixture_destroy(&f);
    /* A group cannot claim a non-whitespace supplier or extend beyond its
     * complete consecutive ordinary contributions. All query outputs survive. */
    CHECK(fixture_build(&f, "Hello\n world", 12, false));
    view = NULL;
    CHECK(create_view(&f, &view));
    runs = view->runs.data;
    for (size_t fault = 0; fault < 2; ++fault)
    {
        const size_t index = fault ? 1u : 0u;
        const litryn_editor_view_run original = runs[index];
        runs[index].ordinary_extension = fault ? 2u : 1u;
        runs[index].ordinary_fragments = fault ? 0u : 1u;
        litryn_editor_caret_candidate candidate = {.run = SIZE_MAX};
        litryn_editor_caret_query_disposition disposition =
            LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
        litryn_editor_caret_reason reason = LITRYN_EDITOR_CARET_REASON_INVALID_UTF8;
        CHECK(litryn_editor_caret_query_display(
                  view, index, f.source, (litryn_source_id){SOURCE_ID}, 1, 12, 0, &disposition,
                  &reason, &candidate, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(candidate.run == SIZE_MAX &&
              disposition == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE &&
              reason == LITRYN_EDITOR_CARET_REASON_INVALID_UTF8);
        runs[index] = original;
    }
    litryn_editor_view_destroy(view);
    fixture_destroy(&f);
    return true;
}
