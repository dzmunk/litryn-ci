#ifndef LITRYN_TEST_BLANK_NAVIGATION_FRAME_H
#define LITRYN_TEST_BLANK_NAVIGATION_FRAME_H

static bool blank_navigation_frames(void)
{
    const struct
    {
        const char *body, *output;
        bool readonly, pair;
    } cases[] = {
        {"A\n\n\\blankline()\n\nB", "doc.forward(body)", false, false},
        {"A\n\n\\blankline()\n\n\\blankline()\n\nB", "doc.forward(body)", false, false},
        {"\\blankline()\n\nA", "doc.forward(body)", false, false},
        {"A\n\n\\blankline()", "doc.forward(body)", false, false},
        {"A \\strong{B} \\emph{C}\n\n\\blankline()\n\nB", "doc.forward(body)", false, false},
        /* Two forwarded bodies: a second call, since a call takes one body. */
        {"A\n\n\\blankline()\n\nB", "doc.forward(body)", false, true},
        {"A\n\n\\blankline()\n\nB", "doc.content({doc.forward(body),doc.forward(body)})", true,
         false},
        {"A\n\n\\blankline()\n\nB", "body", true, false},
        {"A\n\n\\blankline()\n\nB", "doc.content({doc.forward(body),body})", true, false}};

    size_t moves = 0;
    size_t crossings = 0;
    size_t page_crossings = 0;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        test_allocator_state fm = {0};
        test_allocator_state memory = {0};
        litryn_font_opentype *fonts = NULL;
        CHECK(open_fonts(&fm, &fonts, 0));
        const litryn_live_native_policy policy = {.fonts = fonts,
                                                  .hyphenation = TEST_HYPHENATION,
                                                  .measure = LITRYN_LAYOUT_ONE_INCH,
                                                  .page_extent = LITRYN_LAYOUT_ONE_INCH / 3};
        char source[2048];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
                 "\\command(x, takes: blocks){ return %s }\n"
                 "\\x{%s}%s",
                 cases[k].output, cases[k].body,
                 cases[k].pair ? "\n\\x{C\n\n\\blankline()\n\nD}" : "");
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_report document;
        if (!document_success(&f, &document))
        {
            fprintf(stderr, "blank navigation fixture %zu: %s\n", k, source);
            return false;
        }
        litryn_native_presentation frame = {0};
        litryn_native_presentation readonly = {0};
        litryn_native_report report;
        const litryn_evaluated_limits limits = {4000000, 200000, 2000000, 1000, 64000000};
        CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result,
                                                f.source, f.syntax, f.authored, 1, &policy, limits,
                                                16000000, NULL, &frame, &report) == LITRYN_OK);
        CHECK(litryn_native_presentation_create(test_allocator_make(&memory), document.result,
                                                f.source, NULL, NULL, 1, &policy, limits, 16000000,
                                                NULL, &readonly, &report) == LITRYN_OK);
        litryn_text_display_view d;
        litryn_text_display_view r;
        litryn_evaluated_snapshot sem;
        litryn_evaluated_snapshot plain;
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame.frame), &d) == LITRYN_OK);
        CHECK(litryn_text_display_get(litryn_render_frame_display(readonly.frame), &r) ==
              LITRYN_OK);
        CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame.frame), &sem) == LITRYN_OK);
        CHECK(litryn_evaluated_get(litryn_render_frame_semantics(readonly.frame), &plain) ==
              LITRYN_OK);
        CHECK(d.page_count == r.page_count && d.line_count == r.line_count &&
              d.cluster_count == r.cluster_count && d.draw_count == r.draw_count &&
              sem.paragraph_count == plain.paragraph_count && sem.item_count == plain.item_count &&
              sem.text_length == plain.text_length);
        CHECK(d.inline_measure == r.inline_measure && d.mapping_count == r.mapping_count &&
              d.display_length == r.display_length);
#define SAME_PAGE(field) \
    CHECK(litryn_text_display_page_at(&d, i).field == litryn_text_display_page_at(&r, i).field)
#define SAME_LINE(field) \
    CHECK(litryn_text_display_line_at(&d, i).field == litryn_text_display_line_at(&r, i).field)
#define SAME_CLUSTER(field) \
    CHECK(litryn_text_display_cluster_at(&d, i).field == \
          litryn_text_display_cluster_at(&r, i).field)
#define SAME_DRAW(field) \
    CHECK(litryn_text_display_draw_at(&d, i).field == litryn_text_display_draw_at(&r, i).field)
        for (size_t i = 0; i < d.page_count; ++i)
        {
            SAME_PAGE(input_page);
            SAME_PAGE(first_line);
            SAME_PAGE(line_count);
            SAME_PAGE(first_cluster);
            SAME_PAGE(cluster_count);
            SAME_PAGE(first_glyph);
            SAME_PAGE(glyph_count);
            SAME_PAGE(block_extent);
            SAME_PAGE(blank);
            SAME_PAGE(overfull);
        }
        for (size_t i = 0; i < d.line_count; ++i)
        {
            SAME_LINE(input_line);
            SAME_LINE(composition_line);
            SAME_LINE(page);
            SAME_LINE(paragraph);
            SAME_LINE(block_start);
            SAME_LINE(baseline);
            SAME_LINE(block_end);
            SAME_LINE(logical_inline_advance);
            SAME_LINE(optical_inline_advance);
            SAME_LINE(left_protrusion);
            SAME_LINE(right_protrusion);
            SAME_LINE(first_cluster);
            SAME_LINE(cluster_count);
            SAME_LINE(first_glyph);
            SAME_LINE(glyph_count);
        }
        for (size_t i = 0; i < d.cluster_count; ++i)
        {
            SAME_CLUSTER(geometry.source_cluster);
            SAME_CLUSTER(geometry.page);
            SAME_CLUSTER(geometry.line);
            SAME_CLUSTER(geometry.visual_ordinal);
            SAME_CLUSTER(geometry.inline_start);
            SAME_CLUSTER(geometry.shape_advance);
            SAME_CLUSTER(geometry.word_space_delta);
            SAME_CLUSTER(geometry.tracking_delta);
            SAME_CLUSTER(geometry.fixed_tracking);
            SAME_CLUSTER(geometry.inline_end);
            SAME_CLUSTER(geometry.suppressed);
            SAME_CLUSTER(geometry.display_empty);
            SAME_CLUSTER(geometry.first_glyph);
            SAME_CLUSTER(geometry.glyph_count);
            SAME_CLUSTER(logical_start);
            SAME_CLUSTER(logical_length);
            SAME_CLUSTER(first_mapping);
            SAME_CLUSTER(mapping_count);
            SAME_CLUSTER(level);
            SAME_CLUSTER(direction);
        }
        for (size_t i = 0; i < d.draw_count; ++i)
        {
            SAME_DRAW(geometry.source_glyph);
            SAME_DRAW(geometry.source_cluster);
            SAME_DRAW(geometry.page);
            SAME_DRAW(geometry.line);
            SAME_DRAW(geometry.cluster);
            SAME_DRAW(geometry.glyph);
            SAME_DRAW(geometry.face.value);
            SAME_DRAW(geometry.inline_origin);
            SAME_DRAW(geometry.block_origin);
            SAME_DRAW(geometry.inline_advance);
            SAME_DRAW(geometry.block_advance);
            SAME_DRAW(geometry.horizontal_scale_numerator);
            SAME_DRAW(geometry.horizontal_scale_denominator);
            const litryn_text_draw_style ds =
                litryn_text_display_style_at(&d, litryn_text_display_draw_at(&d, i).style);
            const litryn_text_draw_style rs =
                litryn_text_display_style_at(&r, litryn_text_display_draw_at(&r, i).style);
            CHECK(ds.materialized_size == rs.materialized_size &&
                  ds.units_per_em == rs.units_per_em);
        }
#undef SAME_PAGE
#undef SAME_LINE
#undef SAME_CLUSTER
#undef SAME_DRAW
        litryn_native_edit_view edit;
        CHECK(litryn_native_edit_get(frame.interaction.geometry, &edit) == LITRYN_OK);
        CHECK(cases[k].readonly ? !edit.count : edit.count > 0);
        size_t first = SIZE_MAX;
        size_t last = SIZE_MAX;
        for (size_t i = 0; i < edit.count; ++i)
        {
            CHECK(test_cell(frame.interaction.geometry, i).target <
                  litryn_forward_target_count(&frame.edits));
            const litryn_forward_target held = litryn_forward_target_at(
                &frame.edits, NULL, test_cell(frame.interaction.geometry, i).target);
            const litryn_forward_target *t = &held;
            CHECK(test_cell(frame.interaction.geometry, i).navigation_group ==
                  litryn_forward_target_group(&frame.edits, NULL,
                                              test_cell(frame.interaction.geometry, i).target));
            if (first == SIZE_MAX)
                first = t->authority;
            last = t->authority;
            CHECK(t->authority < sem.forward_count &&
                  !litryn_content_forward_at(sem.records.chunks, &(litryn_content_cursor){0},
                                             t->authority)
                       .repeated);
        }
        if (cases[k].pair)
            CHECK(first != last);
        size_t before = memory.attempts;
        const litryn_i64 columns[] = {0, LITRYN_LAYOUT_ONE_INCH / 8, INT64_MIN, INT64_MAX};
        litryn_native_edit_cell *flat = test_cells_copy(frame.interaction.geometry, edit.count);
        CHECK(flat || !edit.count);
        for (size_t i = 0; i < 2 * edit.count; ++i)
            if (blank_valid(flat, i))
                for (unsigned direction = 0; direction < 4; ++direction)
                    for (size_t x = 0; x < sizeof(columns) / sizeof(*columns); ++x)
                    {
                        litryn_native_edit_hit h;
                        litryn_native_edit_hit expected =
                            blank_oracle(flat, edit.count, i, direction, columns[x]);
                        CHECK(litryn_native_edit_move(frame.interaction.geometry, edit.identity, i,
                                                      (litryn_native_edit_direction)direction,
                                                      columns[x], &h) == LITRYN_OK);
                        CHECK(h.outcome == expected.outcome && h.stop.id == expected.stop.id &&
                              h.stop.target == expected.stop.target &&
                              h.stop.page == expected.stop.page &&
                              h.stop.line == expected.stop.line && h.stop.x == expected.stop.x &&
                              h.stop.logical == expected.stop.logical &&
                              h.stop.after == expected.stop.after);
                        if (h.outcome == LITRYN_NATIVE_EDIT_CARET &&
                            h.stop.target != test_cell(frame.interaction.geometry, i / 2).target)
                        {
                            ++crossings;
                            if (h.stop.page != test_cell(frame.interaction.geometry, i / 2).page)
                                ++page_crossings;
                            CHECK(test_cell(frame.interaction.geometry, h.stop.id / 2)
                                      .navigation_group ==
                                  test_cell(frame.interaction.geometry, i / 2).navigation_group);
                        }
                        ++moves;
                    }
        free(flat);
        CHECK(memory.attempts == before);
        litryn_native_presentation_destroy(&readonly);
        litryn_native_presentation_destroy(&frame);
        litryn_document_destroy(document.result);
        destroy(&f);
        litryn_font_opentype_destroy(fonts);
        CHECK(!memory.live_count && !memory.metadata_error && !fm.live_count && !fm.metadata_error);
    }
    CHECK(crossings && page_crossings);
    printf("blank navigation real frames: moves=%zu crossings=%zu page crossings=%zu; unchanged "
           "layout/paint and zero query allocations\n",
           moves, crossings, page_crossings);
    return true;
}
#endif
