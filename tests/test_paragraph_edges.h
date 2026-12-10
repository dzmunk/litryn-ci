/* Paragraph-wide projection, never independent Text/wrapper trimming. */
static bool paragraph_edges(void)
{
    static const struct
    {
        const char *source, *display;
        size_t start, end;
    } cases[] = {
        {"   test", "test", 3, 7},
        {" test", "test", 1, 5},
        {"test ", "test", 0, 4},
        {"test      ", "test", 0, 4},
        {" \t test \t ", "test", 3, 7},
        {"\\space{}test", " test", 0, 12},
        {"test\\space{}", "test ", 0, 12},
        {"   \\space{}test   ", " test", 3, 15},
        {"\n   test   \n", "test", 4, 8},
        {"\r   test   \r", "test", 4, 8},
        {"\r\n   test   \r\n", "test", 5, 9},
        {"\\document\n\n   test   \n ", "test", 14, 18},
        {"one      two", "one two", 0, 12},
        {"Hello \\strong{ world }", "Hello world", 0, 20},
        {"Hello \\strong{ world } tail", "Hello world tail", 0, 27},
        {"   \\strong{Hello}", "Hello", 11, 16},
        {"\\strong{   Hello}", "Hello", 11, 16},
        {"Hello\\strong{   }", "Hello", 0, 5},
        {"\\strong{Hello}   ", "Hello", 8, 13},
        {"\\strong{\\space{}Hello}", " Hello", 8, 21},
        {"\\space{}\\strong{Hello}", " Hello", 0, 21},
        {"\\strong{Hello}\\space{}", "Hello ", 8, 22},
        {"\\emph{ \\strong{ Hello } }", "Hello", 16, 21},
        {"\xc2\xa0test\xc2\xa0", "\xc2\xa0test\xc2\xa0", 0, 8},
        {"Hello   \n    world", "Hello world", 0, 18},
        {"Hello\r\n    world", "Hello world", 0, 16},
        {"Hello\r\t world", "Hello world", 0, 13},
        {"Hello\nworld", "Hello world", 0, 11},
        {"Hello \n world", "Hello world", 0, 13},
        {"Hello\n\\strong{   world }", "Hello world", 0, 22},
        {"Hello \\strong{\n   world\n} tail", "Hello world tail", 0, 30},
        {"Hello\r\\emph{ world } tail", "Hello world tail", 0, 25},
        {"Hello\r\n\\strong{ world } tail", "Hello world tail", 0, 28},
        {"\\strong{\n   Hello}", "Hello", 12, 17},
        {"\\strong{Hello   \n}", "Hello", 8, 13},
        {"Hello\\space{}\n    world", "Hello  world", 0, 23},
        {"Hello\n    \\space{}world", "Hello  world", 0, 23},
        {"Hello\n\\space{}\nworld", "Hello   world", 0, 20},
        {"Hello\n\nworld", "Helloworld", 0, 12},
        {"Hello\n\\format{ world}", "Hello world", 0, 20},
        {"Hello \\format{ world} tail", "Hello world tail", 0, 26},
        {"Hello\n\xc2\xa0world", "Hello \xc2\xa0world", 0, 13},
    };

    for (size_t row = 0; row < COUNT(cases); ++row)
    {
        for (size_t reusable = 0; reusable < 6; ++reusable)
        {
            view_fixture f;
            const size_t length = strlen(cases[row].source);
            CHECK(fixture_build(&f, cases[row].source, length, reusable != 0));
            if (reusable >= 4)
            {
                for (size_t i = 0; i < length; ++i)
                {
                    const char byte = '?';
                    const litryn_source_edit change = {i, 1, &byte, 1};
                    const litryn_source_edit restore = {i, 1, cases[row].source + i, 1};
                    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &change,
                                              1) == LITRYN_OK);
                    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &restore,
                                              1) == LITRYN_OK);
                }
                litryn_authored_sidecar_destroy(f.sidecar);
                litryn_authored_result_destroy(f.authored);
                f.sidecar = NULL;
                f.authored = NULL;
                CHECK(litryn_token_stream_lex(f.tokens, f.source,
                                              litryn_source_revision(f.source)) == LITRYN_OK);
                CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens,
                                               litryn_source_revision(f.source)) == LITRYN_OK);
                CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source,
                                                        f.syntax, (litryn_source_id){SOURCE_ID},
                                                        &f.authored, &f.sidecar,
                                                        NULL) == LITRYN_OK);
            }
            const litryn_u64 revision = litryn_source_revision(f.source);
            litryn_editor_view *view = NULL;
            CHECK(create_view(&f, &view));
            if (reusable >= 2)
            {
                litryn_editor_view *persistent = NULL;
                const litryn_editor_view_request request = request_for(&f);
                litryn_editor_view_preparation_measurement work;
                CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), view,
                                                            &request, &persistent,
                                                            &work) == LITRYN_OK &&
                      work.disposition == LITRYN_EDITOR_VIEW_PREPARED);
                CHECK(litryn_editor_view_persistent_check(persistent) == LITRYN_OK &&
                      editor_views_equal(view, persistent, f.authored, f.authored, f.source,
                                         (litryn_source_id){SOURCE_ID}));
                litryn_editor_view_destroy(view);
                view = persistent;
            }
            if (reusable == 3 || reusable == 5)
            {
                CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
            }
            unsigned char display[128];
            unsigned char source[128];
            size_t at = 0;
            for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
            {
                size_t copied;
                CHECK(litryn_editor_view_copy_run_text(
                          view, i, f.source, (litryn_source_id){SOURCE_ID}, revision, length,
                          display + at, sizeof(display) - at, &copied, NULL) == LITRYN_OK);
                at += copied;
            }
            if (at != strlen(cases[row].display) || memcmp(display, cases[row].display, at) != 0)
            {
                fprintf(stderr, "edge source=%s display=%.*s expected=%s\n", cases[row].source,
                        (int)at, display, cases[row].display);
                CHECK(false);
            }
            CHECK(litryn_source_copy(f.source, revision, 0, length, source) == LITRYN_OK &&
                  memcmp(source, cases[row].source, length) == 0);
            if (strcmp(cases[row].source, "Hello\n\nworld") == 0)
            {
                CHECK(litryn_editor_view_block_count(view) == 2);
                for (size_t block_index = 0; block_index < 2; ++block_index)
                {
                    litryn_editor_view_block block;
                    CHECK(litryn_editor_view_block_at(view, block_index, &block) == LITRYN_OK &&
                          block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH && block.run_count == 1);
                }
            }
            const size_t runs = litryn_editor_view_run_count(view);
            CHECK(runs != 0);
            for (size_t edge = 0; edge < 2; ++edge)
            {
                const size_t index = edge ? runs - 1 : 0;
                size_t width;
                CHECK(litryn_editor_view_copy_run_text(view, index, f.source,
                                                       (litryn_source_id){SOURCE_ID}, revision,
                                                       length, NULL, 0, &width, NULL) == LITRYN_OK);
                litryn_editor_caret_query_disposition disposition;
                litryn_editor_caret_reason reason;
                litryn_editor_caret_candidate candidate;
                CHECK(litryn_editor_caret_query_display(
                          view, index, f.source, (litryn_source_id){SOURCE_ID}, revision, length,
                          edge ? width : 0, &disposition, &reason, &candidate, NULL) == LITRYN_OK);
                if (candidate.source.position != (edge ? cases[row].end : cases[row].start))
                    fprintf(stderr, "source=%s edge=%zu actual=%zu expected=%zu\n",
                            cases[row].source, edge, candidate.source.position,
                            edge ? cases[row].end : cases[row].start);
                CHECK(disposition == LITRYN_EDITOR_CARET_QUERY_FOUND &&
                      candidate.source.position == (edge ? cases[row].end : cases[row].start));
            }
            litryn_editor_view_run first;
            CHECK(litryn_editor_view_run_at(view, 0, &first) == LITRYN_OK);
            if (row == 0)
            {
                litryn_authored_text_fragment hidden;
                CHECK(first.fragment_index == 1 && first.fragment.origin.start == 3 &&
                      first.fragment.origin.length == 4);
                CHECK(litryn_authored_result_text_fragment(f.authored, first.text, 0, &hidden) ==
                          LITRYN_OK &&
                      hidden.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
                      hidden.origin.start == 0 && hidden.origin.length == 3 && hidden.value == ' ');
            }
            if (row == 1)
            {
                CHECK(first.fragment_index == 0 && first.fragment.origin.start == 0 &&
                      first.fragment.origin.length == 5 && first.suppressed_prefix == 1);
            }
            if (strcmp(cases[row].source, "Hello \\strong{ world } tail") == 0)
            {
                litryn_editor_view_run marked;
                litryn_editor_view_run tail;
                CHECK(runs == 3 && litryn_editor_view_run_at(view, 1, &marked) == LITRYN_OK &&
                      litryn_editor_view_run_at(view, 2, &tail) == LITRYN_OK);
                CHECK(first.strong.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
                      marked.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
                      marked.strong.has_supplier && marked.strong.origin.start == 6 &&
                      marked.strong.origin.length == 16 && marked.suppressed_prefix == 1 &&
                      marked.suppressed_suffix == 0 && tail.suppressed_prefix == 1);
            }
            if (strcmp(cases[row].source, "Hello\n\\strong{   world }") == 0)
            {
                litryn_editor_view_run separator;
                litryn_editor_view_run word;
                CHECK(runs == 3 && litryn_editor_view_run_at(view, 1, &separator) == LITRYN_OK &&
                      litryn_editor_view_run_at(view, 2, &word) == LITRYN_OK);
                CHECK(separator.fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE &&
                      separator.fragment.origin.start == 5 &&
                      separator.fragment.origin.length == 1 && separator.ordinary_extension == 0 &&
                      !separator.strong.has_supplier && word.strong.has_supplier &&
                      word.strong.origin.start == 6 && word.strong.origin.length == 18 &&
                      word.fragment.origin.start == 17);
            }
            if (strcmp(cases[row].source, "Hello   \n    world") == 0)
            {
                CHECK(length == 18 && runs == 3);
                litryn_editor_view_run separator;
                CHECK(litryn_editor_view_run_at(view, 1, &separator) == LITRYN_OK);
                CHECK(separator.fragment_index == 1 && separator.fragment.origin.start == 5 &&
                      separator.fragment.origin.length == 3 && separator.ordinary_extension == 5 &&
                      separator.ordinary_fragments == 2);
                for (size_t f_index = 2; f_index < 4; ++f_index)
                {
                    litryn_authored_text_fragment atom;
                    CHECK(litryn_authored_result_text_fragment(f.authored, separator.text, f_index,
                                                               &atom) == LITRYN_OK);
                    CHECK(atom.origin.start == (f_index == 2 ? 8u : 9u) &&
                          atom.origin.length == (f_index == 2 ? 1u : 4u) &&
                          atom.kind == (f_index == 2 ? LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE
                                                     : LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE));
                }
                for (size_t side = 0; side < 2; ++side)
                {
                    litryn_editor_caret_candidate candidate;
                    litryn_editor_caret_query_disposition disposition;
                    litryn_editor_caret_reason reason;
                    CHECK(litryn_editor_caret_query_display(
                              view, 1, f.source, (litryn_source_id){SOURCE_ID}, revision, 18, side,
                              &disposition, &reason, &candidate, NULL) == LITRYN_OK &&
                          disposition == LITRYN_EDITOR_CARET_QUERY_FOUND &&
                          candidate.source.position == (side ? 13u : 5u) &&
                          candidate.source.affinity == (side ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                             : LITRYN_AUTHORED_EDIT_BEFORE_NEXT));
                }
                litryn_editor_selection_range range;
                litryn_editor_selection_disposition disposition;
                CHECK(litryn_editor_selection_resolve_display(
                          view, f.authored, f.source, (litryn_source_id){SOURCE_ID}, revision, 18,
                          (litryn_editor_visual_range){.start = {LITRYN_EDITOR_VISUAL_RUN, 1, 0},
                                                       .end = {LITRYN_EDITOR_VISUAL_RUN, 1, 1}},
                          &disposition, &range, NULL) == LITRYN_OK &&
                      disposition == LITRYN_EDITOR_SELECTION_MAPPED && range.selection.start == 5 &&
                      range.selection.length == 8);
            }
            for (size_t run = 0; run < runs; ++run)
            {
                litryn_editor_caret_map *map = NULL;
                CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, run, f.source,
                                                     (litryn_source_id){SOURCE_ID}, revision,
                                                     length, &map) == LITRYN_OK);
                for (size_t i = 0; i < litryn_editor_caret_map_stop_count(map); ++i)
                {
                    litryn_editor_caret_stop stop;
                    CHECK(litryn_editor_caret_map_stop(map, i, &stop) == LITRYN_OK &&
                          stop.source.position >= cases[row].start &&
                          stop.source.position <= cases[row].end);
                    litryn_editor_caret_candidate candidate;
                    litryn_editor_caret_query_disposition disposition;
                    litryn_editor_caret_reason reason;
                    CHECK(litryn_editor_caret_query_display(
                              view, run, f.source, (litryn_source_id){SOURCE_ID}, revision, length,
                              stop.display_byte_offset, &disposition, &reason, &candidate,
                              NULL) == LITRYN_OK &&
                          disposition == LITRYN_EDITOR_CARET_QUERY_FOUND &&
                          candidate.source.position == stop.source.position &&
                          candidate.source.affinity == stop.source.affinity);
                }
                litryn_editor_caret_map_destroy(map);
            }
            for (size_t p = 0; p <= length; ++p)
            {
                if (p >= cases[row].start && p <= cases[row].end &&
                    !(strcmp(cases[row].source, "Hello   \n    world") == 0 && p > 5 && p < 13) &&
                    !(strcmp(cases[row].source, "Hello \n world") == 0 && p > 5 && p < 8))
                {
                    continue;
                }
                for (size_t side = 0; side < 2; ++side)
                {
                    litryn_editor_visual_target target = {.index = SIZE_MAX};
                    litryn_editor_caret_location_disposition found;
                    litryn_editor_caret_location_reason reason;
                    const litryn_authored_edit_caret caret = {
                        {SOURCE_ID},
                        revision,
                        p,
                        side ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                             : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), view,
                                                            f.source, (litryn_source_id){SOURCE_ID},
                                                            revision, length, caret, &found,
                                                            &reason, &target, NULL) == LITRYN_OK &&
                          found == LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND &&
                          target.index == SIZE_MAX);
                }
            }
            litryn_editor_view_destroy(view);
            fixture_destroy(&f);
        }
    }
    /* A hidden literal prefix is relied-on source, so invalid UTF-8 after that
     * prefix also makes its supplier query noninteractive. */
    {
        view_fixture f;
        const char source[] = "Hello\n w\xff";
        CHECK(fixture_build(&f, source, sizeof(source) - 1, true));
        litryn_editor_view *view = NULL;
        CHECK(create_view(&f, &view));
        litryn_editor_caret_query_disposition disposition;
        litryn_editor_caret_reason reason;
        litryn_editor_caret_candidate candidate = {.run = SIZE_MAX};
        CHECK(litryn_editor_caret_query_display(view, 1, f.source, (litryn_source_id){SOURCE_ID}, 1,
                                                sizeof(source) - 1, 1, &disposition, &reason,
                                                &candidate, NULL) == LITRYN_OK &&
              disposition == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE &&
              reason == LITRYN_EDITOR_CARET_REASON_INVALID_UTF8 && candidate.run == SIZE_MAX);
        litryn_editor_view_destroy(view);
        fixture_destroy(&f);
    }
    return true;
}
