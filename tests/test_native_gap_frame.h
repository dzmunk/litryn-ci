#ifndef LITRYN_TEST_NATIVE_GAP_FRAME_H
#define LITRYN_TEST_NATIVE_GAP_FRAME_H

/* Expected logical positions are fixture facts. The independent physical oracle
 * scans final clusters directly, not the reader of a line's gaps or captured edit cells. */
static bool vacant_frames(void)
{
    const struct
    {
        const char *output, *body, *outside;
        size_t targets, logical;
        unsigned font;
    } cases[] = {
        {"doc.content({doc.text('Important: '),doc.forward(body)})", "", "", 1, 10, 0},
        {"doc.content({doc.forward(body),doc.text('Suffix')})", "", "", 1, 0, 0},
        {"doc.content({doc.text('A'),doc.forward(body),doc.text('B')})", "", "", 1, 1, 0},
        {"doc.content({doc.text('אבג'),doc.forward(body)})", "", "", 1, 6, 0},
        {"doc.content({doc.text('f'),doc.forward(body),doc.text('i')})", "", "", 1, 1, 1},
        {"doc.content({doc.text('e'),doc.forward(body),doc.text('́')})", "", "", 1, 1, 0},
        {"doc.forward(body)", "", "", 0, 0, 0},
        {"doc.content({doc.forward(body),doc.text(' / '),doc.forward(body)})", "", "", 0, 0, 0},
        {"doc.content({doc.forward(body),doc.text(' / '),body})", "", "", 0, 0, 0},
        {"doc.content({doc.text('P'),doc.forward(body)})", " ", "", 0, 0, 0},
        {"doc.content({doc.text('P'),doc.forward(body)})", "\t", "", 0, 0, 0},
        {"doc.content({doc.text('P'),doc.forward(body)})", "--[[comment]]", "", 0, 0, 0},
        {"doc.content({doc.text('P'),doc.forward(body)})", "\n\n", "", 1, 1, 0},
        {"doc.content({doc.text('P'),doc.strong({body=doc.content({doc.forward(body)})})"
         "})",
         "", "", 1, 1, 0},
        {"doc.content({doc.text('P'),doc.forward(body)})", "", "A \\strong{ } B\n\n", 1, 4, 0},
        {"doc.content({doc.text('abc'),doc.forward(body),doc.text('אבג')})", "", "", 1, 3, 0},
        {"doc.content({doc.text('Important: '),doc.forward(body),doc.text('continues here')})", "",
         "", 1, 11, 0},
        {"doc.content({doc.text('A-'),doc.forward(body),doc.text('B')})", "", "", 1, 2, 0},
        /* Two vacant forwards in one paragraph: two calls, since a call takes one body. */
        {"doc.content({doc.text('L'),doc.forward(body),doc.text('R')})", "", "", 2, 1, 0},
        {"doc.content({doc.text('A '),doc.forward(body),doc.text(' B')})", "", "", 0, 0, 0},
        {"doc.forward(body)", "", "Outside", 0, 0, 0},
        {"doc.content({doc.text('P'),body})", "", "", 0, 0, 0},
        {"doc.content({doc.text('P'),doc.content({})})", "", "", 0, 0, 0},
    };

    size_t staged = 0;
    size_t interiors = 0;
    size_t ambiguous = 0;
    size_t overlaps = 0;
    size_t zero = 0;
    size_t trailing = 0;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        test_allocator_state fm = {0};
        test_allocator_state memory = {0};
        litryn_font_opentype *fonts = NULL;
        CHECK(open_fonts(&fm, &fonts, cases[k].font));
        litryn_live_native_policy policy = {.fonts = fonts,
                                            .hyphenation = TEST_HYPHENATION,
                                            .measure = LITRYN_LAYOUT_ONE_INCH * 3,
                                            .page_extent = LITRYN_LAYOUT_ONE_INCH};
        if (k == 17)
            policy.measure = LITRYN_LAYOUT_ONE_INCH / 6;
        char source[2048];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\")\n\\document(style:basic)\n"
                 "\\command(x, takes: inline){ return %s }\n"
                 "\n"
                 "%s%s\\x{%s}",
                 cases[k].output, cases[k].outside, k == 18 ? "\\x{}" : "", cases[k].body);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_report document;
        CHECK(document_success(&f, &document));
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
        CHECK(litryn_text_display_get(litryn_render_frame_display(frame.frame), &d) == LITRYN_OK);
        CHECK(litryn_text_display_get(litryn_render_frame_display(readonly.frame), &r) ==
              LITRYN_OK);
        CHECK(litryn_evaluated_get(litryn_render_frame_semantics(frame.frame), &sem) == LITRYN_OK);
        CHECK(d.page_count == r.page_count && d.line_count == r.line_count &&
              d.cluster_count == r.cluster_count && d.draw_count == r.draw_count);
        for (size_t i = 0; i < d.draw_count; ++i)
            CHECK(litryn_text_display_draw_at(&d, i).geometry.glyph ==
                      litryn_text_display_draw_at(&r, i).geometry.glyph &&
                  litryn_text_display_draw_at(&d, i).geometry.inline_origin ==
                      litryn_text_display_draw_at(&r, i).geometry.inline_origin &&
                  litryn_text_display_draw_at(&d, i).geometry.block_origin ==
                      litryn_text_display_draw_at(&r, i).geometry.block_origin);
        /* The gaps stand among the other targets in reading order. */
        litryn_forward_target gap = {0};
        size_t vacant = 0;
        for (size_t i = 0, end = 0; i < litryn_forward_target_count(&frame.edits); ++i)
        {
            const litryn_forward_target t = litryn_forward_target_at(&frame.edits, NULL, i);
            const bool empty = t.kind == LITRYN_FORWARD_TARGET_GAP;
            CHECK(
                t.logical_start >= end && (!empty || (!t.logical_length && t.forwarded)) &&
                (litryn_forward_gap_from(&frame.edits, NULL, i, SIZE_MAX) == i) == empty &&
                (!empty || !t.logical_start ||
                 litryn_forward_gap_from(&frame.edits, NULL, i, t.logical_start - 1) == SIZE_MAX));
            end = t.logical_start + t.logical_length;
            gap = empty ? t : gap;
            vacant += empty;
        }
        if (vacant != cases[k].targets)
            fprintf(stderr, "vacant fixture %zu targets %zu expected %zu\n", k, vacant,
                    cases[k].targets);
        CHECK(vacant == cases[k].targets);
        CHECK(litryn_forward_gap_from(&frame.edits, NULL, litryn_forward_target_count(&frame.edits),
                                      SIZE_MAX) == SIZE_MAX);
        for (size_t i = 0; i < sem.mapping_count; ++i)
            for (size_t j = 0; j < i; ++j)
            {
                const litryn_text_mapping ma =
                    litryn_text_mapping_at(&sem.records, &(litryn_text_cursor){0}, i);
                const litryn_text_mapping mb =
                    litryn_text_mapping_at(&sem.records, &(litryn_text_cursor){0}, j);
                const litryn_text_mapping *a = &ma;
                const litryn_text_mapping *b = &mb;
                if (a->logical_length && b->logical_length &&
                    a->logical_start < b->logical_start + b->logical_length &&
                    b->logical_start < a->logical_start + a->logical_length)
                    ++overlaps;
            }
        litryn_native_gaps gaps;
        litryn_native_gap_placement shown[3];
        size_t shown_count = 0;
        CHECK(litryn_native_gaps_of(readonly.frame, &frame.edits, &gaps) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_native_gaps_of(frame.frame, &frame.edits, &gaps) == LITRYN_OK);
        for (size_t i = 0; i < d.line_count; ++i)
        {
            litryn_native_gaps_line(&gaps, i);
            while (shown_count < 3 && litryn_native_gaps_next(&gaps, &shown[shown_count]))
                CHECK(shown[shown_count++].line == i);
        }
        CHECK(shown_count < 3);
        /* A line has its gaps whichever was read before it. */
        for (size_t i = d.line_count, left = shown_count; i-- > 0;)
        {
            size_t first = left;
            while (first && shown[first - 1].line == i)
                --first;
            litryn_native_gaps_line(&gaps, i);
            litryn_native_gap_placement again;
            for (size_t j = first; j < left; ++j)
                CHECK(litryn_native_gaps_next(&gaps, &again) && again.target == shown[j].target &&
                      again.x == shown[j].x);
            CHECK(!litryn_native_gaps_next(&gaps, &again));
            left = first;
        }
        if (k == 0)
        {
            size_t before = memory.attempts;
            litryn_native_presentation candidate = {0};
            CHECK(litryn_native_presentation_create(
                      test_allocator_make(&memory), document.result, f.source, f.syntax, f.authored,
                      2, &policy, limits, 16000000, NULL, &candidate, &report) == LITRYN_OK);
            size_t allocations = memory.attempts - before;
            litryn_native_presentation_destroy(&candidate);
            for (size_t fail = 1; fail <= allocations; ++fail)
            {
                size_t live = memory.live_count;
                memory.fail_on_attempt = memory.attempts + fail;
                candidate = frame;
                CHECK(litryn_native_presentation_create(test_allocator_make(&memory),
                                                        document.result, f.source, f.syntax,
                                                        f.authored, 2, &policy, limits, 16000000,
                                                        NULL, &candidate, &report) != LITRYN_OK &&
                      candidate.frame == frame.frame && memory.live_count == live);
                memory.fail_on_attempt = 0;
                candidate = (litryn_native_presentation){0};
                CHECK(litryn_native_presentation_create(test_allocator_make(&memory),
                                                        document.result, f.source, f.syntax,
                                                        f.authored, 2, &policy, limits, 16000000,
                                                        NULL, &candidate, &report) == LITRYN_OK);
                litryn_native_presentation_destroy(&candidate);
                CHECK(memory.live_count == live);
            }
            printf("vacant presentation allocation failure/retry sites=%zu\n", allocations);
        }

        if (cases[k].targets == 1)
        {
            CHECK(gap.logical_start == cases[k].logical &&
                  (*cases[k].body || gap.gap_position == strlen(source) - 1));
            size_t matches = 0;
            size_t page = SIZE_MAX;
            size_t line = SIZE_MAX;
            litryn_i64 x = 0;
            bool interior = false, different = false;
            for (size_t i = 0; i < d.cluster_count; ++i)
            {
                const litryn_text_display_cluster c_record = litryn_text_display_cluster_at(&d, i);
                const litryn_text_display_cluster *c = &c_record;
                const litryn_glyph_geometry_cluster *g = &c->geometry;
                if (g->suppressed || g->display_empty || !c->logical_length)
                    continue;
                const size_t offset = cases[k].logical;
                const size_t end = c->logical_start + c->logical_length;
                if (offset > c->logical_start && offset < end)
                    interior = true;
                for (unsigned side = 0; side < 2; ++side)
                    if (offset == (side ? end : c->logical_start))
                    {
                        litryn_i64 left =
                            g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
                        litryn_i64 right =
                            g->inline_start > g->inline_end ? g->inline_start : g->inline_end;
                        litryn_i64 ex = ((side != 0) != (c->direction == LITRYN_TYPESETTING_RTL))
                                            ? right
                                            : left;
                        if (matches && (page != g->page || line != g->line || x != ex))
                            different = true;
                        ++matches;
                        page = g->page;
                        line = g->line;
                        x = ex;
                    }
            }
            if (interior)
                ++interiors;
            if (different)
                ++ambiguous;
            CHECK(shown_count == (matches && !interior && !different ? 1u : 0u));
            if (shown_count)
            {
                const litryn_native_gap_placement *p = shown;
                CHECK(p->x == x && p->page == page && p->line == line &&
                      p->logical == cases[k].logical);
                if (p->left == p->right)
                    ++zero;
                else
                {
                    ++trailing;
                    /* The free side of the line: an RTL line starts at the right. */
                    CHECK((p->left == x && p->right == policy.measure) ||
                          (p->right == x && p->left == 0));
                }
                for (size_t i = 0; i < d.cluster_count; ++i)
                {
                    const litryn_text_display_cluster g_record =
                        litryn_text_display_cluster_at(&d, i);
                    const litryn_glyph_geometry_cluster *g = &g_record.geometry;
                    if (g->line != line || g->suppressed || g->display_empty ||
                        !litryn_text_display_cluster_at(&d, i).logical_length)
                        continue;
                    litryn_i64 left =
                        g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
                    litryn_i64 right =
                        g->inline_start > g->inline_end ? g->inline_start : g->inline_end;
                    CHECK(p->left == p->right || p->right <= left || p->left >= right);
                }
                ++staged;
            }
        }
        if (k == 17)
            CHECK(d.line_count == 2 && !shown_count);
        if (k == 18)
            CHECK(shown_count == 2 && shown[0].target != shown[1].target);
        litryn_native_presentation_destroy(&readonly);
        litryn_native_presentation_destroy(&frame);
        litryn_document_destroy(document.result);
        destroy(&f);
        litryn_font_opentype_destroy(fonts);
        CHECK(!memory.live_count && !memory.metadata_error && !fm.live_count && !fm.metadata_error);
    }
    CHECK(interiors >= 2 && ambiguous >= 1 && overlaps >= 1 && zero >= 1 && trailing >= 1);
    printf("vacant real-frame oracle: staged=%zu cluster interiors=%zu ambiguous=%zu overlapping "
           "maps=%zu zero-width=%zu trailing=%zu\n",
           staged, interiors, ambiguous, overlaps, zero, trailing);
    return true;
}
#endif
