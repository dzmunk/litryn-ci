/* Footnotes below text, in balanced frames too. Included by test_paragraph_optimizer.c, after the
 * builders these use. */

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.notes) below text without keeps, each note a
 * body paragraph of its own, every line forced by \newline and 20 high, the gap above an area 5:
 * in which region each line stands. */
static bool footnote_areas(void)
{
    static const struct
    {
        const char *name, *text;
        litryn_layout_unit extents[4];
        size_t regions;
        size_t marks[4]; /* The text line holding each note's mark. */
        size_t notes;
        const char *stands; /* Each line's region, the text's and then each note's; -: overset. */
        size_t areas;
        size_t cap;                 /* The note (from one) whose body has a drop cap, or 0. */
        unsigned depth;             /* Its lines. */
        litryn_paragraph_keep keep; /* Every note's. */
    } cases[] = {
        {"a note at its line's foot",
         "a\\newline()b\\newline()c\n\nn",
         {200},
         1,
         {1},
         1,
         "000 0",
         1,
         0,
         0,
         {0}},
        {"a note split into the next region",
         "a\\newline()b\\newline()c\\newline()d\n\nn\\newline()n\\newline()n\\newline()n\\newline()"
         "n\\newline()n",
         {100, 100, 100},
         3,
         {0},
         1,
         "0122 000111",
         2,
         0,
         0,
         {0}},
        {"the referencing line moves on",
         "a\\newline()b\\newline()c\n\nn\\newline()n",
         {60, 60, 60},
         3,
         {1},
         1,
         "012 12",
         2,
         0,
         0,
         {0}},
        {"a line waits for a carry",
         "a\\newline()b\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\n\nm",
         {60, 60, 60, 60},
         4,
         {0, 1},
         2,
         "03 01122 3",
         4,
         0,
         0,
         {0}},
        /* The area stays, the text was placed above it; its line follows the text's. */
        {"overset text places no note line",
         "a\\newline()b\\newline()c\\newline()d\n\nn",
         {60},
         1,
         {0},
         1,
         "0--- -",
         1,
         0,
         0,
         {0}},
        {"a carry goes on past the text",
         "a\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()"
         "n",
         {100, 100, 100},
         3,
         {0},
         1,
         "0 00011112",
         3,
         0,
         0,
         {0}},
        {"two notes on one line",
         "a\\newline()b\n\nn\\newline()n\n\nm\\newline()m",
         {100, 100},
         2,
         {0, 0},
         2,
         "01 00 01",
         2,
         0,
         0,
         {0}},
        {"a carry past the last region is overset",
         "a\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
         {60, 60},
         2,
         {0},
         1,
         "0 011---",
         2,
         0,
         0,
         {0}},
        /* Its first line alone would fit below b; its cap's two do not, so b moves on. */
        {"a drop cap's lines move on together",
         "a\\newline()b\\newline()c\n\nn\\newline()n\\newline()n",
         {70, 70, 70},
         3,
         {1},
         1,
         "012 112",
         2,
         1,
         2,
         {0}},
        /* A body of one line under a cap three lines deep stands as deep as three. */
        {"a body shorter than its drop cap",
         "a\\newline()b\n\nn\n\nm",
         {100, 100},
         2,
         {0, 1},
         2,
         "01 0 1",
         2,
         1,
         3,
         {0}},
        /* Two of its three lines would fit below g, so g moves on with it whole. */
        {"a short note stays whole",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\\newline()g\\newline()h\n\n"
         "n\\newline()n\\newline()n",
         {200, 200},
         2,
         {6},
         1,
         "00000011 111",
         1,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
        /* Five of its six lines would fit; the last would stand alone, so four do. */
        {"a note parts with two lines on each side",
         "a\\newline()b\\newline()c\\newline()d\n\n"
         "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
         {200, 200},
         2,
         {3},
         1,
         "0000 000011",
         2,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
        {"a note kept together",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\n\n"
         "n\\newline()n\\newline()n\\newline()n",
         {240, 240},
         2,
         {5},
         1,
         "000000 0000",
         1,
         0,
         0,
         {.together = true}},
        /* No region holds a line and the whole note, nor twice what they ask for. */
        {"a note's keeps give way in a short region",
         "a\\newline()b\\newline()c\n\nn\\newline()n\\newline()n",
         {60, 60, 60, 60},
         4,
         {1},
         1,
         "013 122",
         2,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
        {"a carry kept together gives way in an empty region",
         "a\n\nn\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n",
         {60, 60, 60, 60},
         4,
         {0},
         1,
         "0 011223",
         4,
         0,
         0,
         {.together = true}},
        /* The first note's carry leaves b's three lines no place above its own note's: b opens the
         * region, and takes one of them. */
        {"keeps give way for the line that opens its region",
         "a\\newline()b\\newline()c\n\n"
         "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()"
         "n\\newline()"
         "n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\\newline()n\n\n"
         "m\\newline()m\\newline()m",
         {200, 200, 200},
         3,
         {0, 1},
         2,
         "012 000000001111111 122",
         3,
         0,
         0,
         {.minimum_before = 2, .minimum_after = 2}},
    };

    static const unsigned char identity[] = "constant-native-height";
    const litryn_layout_unit gap = 5;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs == 1 + cases[k].notes);
        litryn_paragraph_region regions[4];
        for (size_t r = 0; r < cases[k].regions; ++r)
            regions[r] = (litryn_paragraph_region){55, cases[k].extents[r]};
        /* The marks: where the stated lines start, as composition without notes breaks them. */
        litryn_paragraph_flow plain = {
            .regions = regions, .region_count = cases[k].regions, .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &plain;
        litryn_paragraph_optimizer_report plain_report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &plain_report, &v));
        size_t marks[4];
        unsigned char cap_lines[4] = {0};
        litryn_layout_unit cap_widths[4], cap_pitches[4];
        size_t cap_ends[4];
        for (size_t i = 0; i < paragraphs; ++i)
        {
            cap_widths[i] = 5;
            cap_pitches[i] = 20;
            cap_ends[i] = 1;
        }
        if (cases[k].cap)
            cap_lines[cases[k].cap] = (unsigned char)cases[k].depth;
        for (size_t n = 0; n < cases[k].notes; ++n)
        {
            marks[n] = litryn_paragraph_optimizer_line_at(v.result, cases[k].marks[n])
                           .selected.logical_start +
                       (n && cases[k].marks[n] == cases[k].marks[n - 1]);
        }
        litryn_text_notes notes;
        CHECK(footnotes(&notes, &s.tv, marks, cases[k].notes));
        litryn_paragraph_flow flow = plain;
        flow.notes = &notes;
        flow.note_count = cases[k].notes;
        flow.note_gap = gap;
        if (cases[k].cap)
        {
            flow.cap_lines = cap_lines;
            flow.cap_widths = cap_widths;
            flow.cap_pitches = cap_pitches;
            flow.cap_ends = cap_ends;
            flow.cap_count = paragraphs;
        }
        litryn_paragraph_keep keeps[4] = {0};
        for (size_t n = 0; n < cases[k].notes; ++n)
            keeps[n + 1] = cases[k].keep;
        if (cases[k].keep.together || cases[k].keep.minimum_before)
        {
            flow.keeps = keeps;
            flow.keep_count = paragraphs;
        }
        q.flow = &flow;
        litryn_paragraph_optimizer_report report;
        litryn_paragraph_optimizer_view w;
        CHECK(optimize(&q, &report, &w));
        /* The lines stand in their regions one below the other, the text's from the top and the
         * notes' from their area's, and the overset ones below them all. */
        char stands[48];
        size_t shown = 0;
        litryn_layout_unit text_feet[5] = {0}, area_feet[5] = {0};
        CHECK(w.line_count + paragraphs < sizeof(stands));
        for (size_t i = 0; i < w.line_count; ++i)
        {
            const litryn_paragraph_optimizer_line line =
                litryn_paragraph_optimizer_line_at(w.result, i);
            const litryn_paragraph_optimizer_paragraph in =
                litryn_paragraph_optimizer_paragraph_at(w.result, line.selected.paragraph);
            const size_t region = line.flow.region;
            const bool stood = region < cases[k].regions;
            const bool note = line.selected.paragraph != 0;
            CHECK(region <= cases[k].regions && line.flow.area == (note && stood));
            CHECK(!line.flow.area || area_of(&w, region).lines);
            litryn_layout_unit *foot = note && stood ? &area_feet[region] : &text_feet[region];
            CHECK(line.flow.block_start == *foot);
            *foot += line.flow.above + line.flow.below;
            if (note && cases[k].cap == line.selected.paragraph && in.line_count < cases[k].depth &&
                i + 1 == in.first_line + in.line_count)
                *foot += 20 * (litryn_layout_unit)(cases[k].depth - in.line_count);
            if (note && i == in.first_line)
                stands[shown++] = ' ';
            stands[shown++] = stood ? (char)('0' + region) : '-';
        }
        stands[shown] = 0;
        if (strcmp(stands, cases[k].stands) != 0)
            fprintf(stderr, "footnotes, %s: in regions \"%s\", not \"%s\"\n", cases[k].name, stands,
                    cases[k].stands);
        CHECK(!strcmp(stands, cases[k].stands) && area_count(&w) == cases[k].areas);
        for (size_t r = 0; r < cases[k].regions; ++r)
            CHECK(area_of(&w, r).height == area_feet[r] || text_feet[cases[k].regions]);
        CHECK(differential(&q, true, false, NULL));
        /* Reuse, warm and again, and the complete traversal, place the same lines and areas. */
        litryn_paragraph_reuse *reuse;
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse) == LITRYN_OK);
        q.reuse = reuse;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        litryn_record_ids ids = {0};
        litryn_line_origin origins[32] = {0};
        q.ids = &ids;
        for (unsigned warm = 0; warm < 2; ++warm)
        {
            litryn_paragraph_optimizer_report r;
            litryn_paragraph_optimizer_view z;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, NULL,
                                                               &r) == LITRYN_OK &&
                  r.result);
            CHECK(litryn_paragraph_optimizer_get(r.result, &z) == LITRYN_OK &&
                  same_placement(&z, &w) && same_areas(&z, &w));
            /* The trial measures the bodies alone. Discarding it must return their
             * origins to the final placement, even across a region boundary. */
            CHECK(warm == 0 || r.reuse_misses == 0);
            CHECK(z.line_count == w.line_count);
            for (size_t i = 0; i < z.line_count; ++i)
            {
                const litryn_line_origin origin =
                    litryn_paragraph_optimizer_line_at(z.result, i).origin;
                CHECK(origin.making);
                CHECK(!warm ||
                      (origin.making == origins[i].making && origin.index == origins[i].index));
                origins[i] = origin;
            }
            litryn_paragraph_optimizer_destroy(r.result);
        }
        /* Even a warm plan must refuse a list of another count than told. */
        if (flow.note_count == 2)
        {
            litryn_paragraph_flow bad = flow;
            bad.note_count = 1;
            litryn_paragraph_optimizer_request changed = q;
            changed.flow = &bad;
            litryn_paragraph_optimizer_report refused = {0};
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &changed,
                                                               NULL, &refused) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !refused.result);
        }
        if (k == 6)
        {
            /* An edit outside the notes composes its paragraph alone, and one inside a note that
             * body, once; each equal to cold. */
            static const char *const edited[2] = {
                "x\\newline()b\n\nn\\newline()n\n\nm\\newline()m",
                "x\\newline()b\n\nn\\newline()n\n\nq\\newline()m"};
            for (size_t e = 0; e < 2; ++e)
            {
                setup t = {0};
                CHECK(prepare(&t, edited[e], 0, &b, LITRYN_TYPESETTING_LTR) && hyphenate(&t, &l));
                litryn_paragraph_optimizer_request eq = request(&t, &b, &p, 55);
                eq.flow = &flow;
                litryn_paragraph_optimizer_report cold;
                litryn_paragraph_optimizer_view cv;
                CHECK(optimize(&eq, &cold, &cv));
                eq.reuse = reuse;
                eq.reuse_identity = identity;
                eq.reuse_identity_length = sizeof(identity);
                litryn_paragraph_optimizer_report r;
                litryn_paragraph_optimizer_view z;
                CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &eq,
                                                                   NULL, &r) == LITRYN_OK &&
                      r.result);
                CHECK(litryn_paragraph_optimizer_get(r.result, &z) == LITRYN_OK &&
                      same_placement(&z, &cv) && same_areas(&z, &cv));
                if (r.reuse_misses != 1)
                    fprintf(stderr, "footnotes: edit %zu composed %zu paragraphs\n", e,
                            r.reuse_misses);
                CHECK(r.reuse_misses == 1);
                litryn_paragraph_optimizer_destroy(r.result);
                litryn_paragraph_optimizer_destroy(cold.result);
                cleanup(&t);
            }
        }
        q.reuse = NULL;
        litryn_paragraph_optimizer_report complete;
        litryn_paragraph_optimizer_view z;
        CHECK(litryn_paragraph_optimizer_build_interactive(
                  litryn_allocator_system(), &q,
                  &(litryn_paragraph_interactive_options){.complete_traversal = true},
                  &complete) == LITRYN_OK &&
              complete.result);
        CHECK(litryn_paragraph_optimizer_get(complete.result, &z) == LITRYN_OK &&
              same_placement(&z, &w));
        litryn_paragraph_optimizer_destroy(complete.result);
        if (k == 1)
        {
            /* A mark without a body, one where its body begins, a body past the last paragraph; a
             * negative gap, a negative measure. */
            const size_t body = litryn_typesetting_paragraph_at(&s.tv, 1).logical_start;
            const litryn_text_note_place wrong[3][2] = {
                {{0, marks[0]}}, {{0, body}, {1, body}}, {{0, marks[0]}, {2, body}}};

            for (unsigned c = 0; c < 5; ++c)
            {
                litryn_paragraph_flow bad = flow;
                litryn_text_notes list = {0};
                for (size_t n = 0; c < 3 && n < (c ? 2u : 1u); ++n)
                    CHECK(litryn_text_notes_add(&list, litryn_allocator_system(), n != 0,
                                                wrong[c][n]) == LITRYN_OK);
                if (c < 3)
                {
                    CHECK(litryn_text_notes_finish(&list) == LITRYN_OK);
                    bad.notes = &list;
                }
                if (c == 3)
                    bad.note_gap = -1;
                if (c == 4)
                    bad.note_measure = -1;
                litryn_paragraph_optimizer_request o2 = q;
                o2.flow = &bad;
                litryn_paragraph_optimizer_report refused = {0};
                CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &o2, &refused) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      !refused.result);
                litryn_text_notes_destroy(&list);
            }
            /* Every allocation failure leaves nothing behind. */
            test_allocator_state memory = {0};
            litryn_paragraph_optimizer_report probe;
            CHECK(litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe) ==
                      LITRYN_OK &&
                  probe.result);
            const size_t sites = memory.attempts;
            litryn_paragraph_optimizer_destroy(probe.result);
            for (size_t fail = 1; fail <= sites; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                const litryn_result failed =
                    litryn_paragraph_optimizer_build(test_allocator_make(&memory), &q, &probe);
                if (failed != LITRYN_ERROR_OUT_OF_MEMORY)
                    fprintf(stderr, "footnotes: allocation %zu of %zu failed as %d\n", fail, sites,
                            (int)failed);
                CHECK(failed == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memory.live_count && !memory.metadata_error);
            }
            /* Warm, through a store of the failing allocator (the bodies' scratch store is
             * its): every failure leaves the store as it was, and the next build finds every
             * plan. */
            test_allocator_state warm_memory = {0};
            litryn_paragraph_reuse *store;
            CHECK(litryn_paragraph_reuse_create(test_allocator_make(&warm_memory), &store) ==
                  LITRYN_OK);
            litryn_paragraph_optimizer_request wq = q;
            wq.reuse = store;
            wq.reuse_identity = identity;
            wq.reuse_identity_length = sizeof(identity);
            for (unsigned warm = 0; warm < 2; ++warm)
            {
                CHECK(litryn_paragraph_optimizer_build_interactive(
                          test_allocator_make(&warm_memory), &wq, NULL, &probe) == LITRYN_OK &&
                      probe.result);
                litryn_paragraph_optimizer_destroy(probe.result);
            }
            const size_t retained = warm_memory.live_count;
            const size_t before = warm_memory.attempts;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&warm_memory),
                                                               &wq, NULL, &probe) == LITRYN_OK &&
                  probe.result && probe.reuse_misses == 0);
            const size_t warm_sites = warm_memory.attempts - before;
            litryn_paragraph_optimizer_destroy(probe.result);
            CHECK(warm_memory.live_count == retained);
            for (size_t fail = 1; fail <= warm_sites; ++fail)
            {
                warm_memory.fail_on_attempt = warm_memory.attempts + fail;
                probe = (litryn_paragraph_optimizer_report){0};
                const litryn_result failed = litryn_paragraph_optimizer_build_interactive(
                    test_allocator_make(&warm_memory), &wq, NULL, &probe);
                warm_memory.fail_on_attempt = 0;
                if (failed != LITRYN_ERROR_OUT_OF_MEMORY)
                    fprintf(stderr, "footnotes warm: allocation %zu of %zu failed as %d\n", fail,
                            warm_sites, (int)failed);
                CHECK(failed == LITRYN_ERROR_OUT_OF_MEMORY && !probe.result);
                CHECK(warm_memory.live_count == retained && !warm_memory.metadata_error);
            }
            litryn_paragraph_optimizer_view z2;
            CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&warm_memory),
                                                               &wq, NULL, &probe) == LITRYN_OK &&
                  probe.result && probe.reuse_misses == 0 &&
                  litryn_paragraph_optimizer_get(probe.result, &z2) == LITRYN_OK &&
                  same_placement(&z2, &w));
            litryn_paragraph_optimizer_destroy(probe.result);
            litryn_paragraph_reuse_destroy(store);
            CHECK(!warm_memory.live_count && !warm_memory.metadata_error);
        }
        litryn_paragraph_reuse_destroy(reuse);
        litryn_paragraph_optimizer_destroy(report.result);
        litryn_paragraph_optimizer_destroy(plain_report.result);
        litryn_text_notes_destroy(&notes);
        cleanup(&s);
    }
    puts("PASS footnotes: areas at the regions' feet, splits, carries first, a waiting line, "
         "overset, a drop cap's lines together; reuse equals cold and composes only what an edit "
         "changed");
    return true;
}

/* Footnotes in a balanced frame (litryn_paragraph_flow.balance and notes): the balanced
 * extent holds each column's text and its footnote area. The oracle composes again, cold and
 * without balancing, with both columns cut to every extent from 1 to the frame's own: of those at
 * which every text and note line is placed in the frame, the least splitting the fewest notes
 * between the columns is the balanced one, and its lines, places and areas are the balanced ones.
 * A note carried into the frame from the one before it takes its columns' room at each extent
 * tried, and splitting it there counts from one of the frame's columns to the next: the search
 * goes from one extent at which a line or note more fits to the next, in few trials. */
static bool footnote_balance(void)
{
#define LINES3(x) x "\\newline()" x "\\newline()" x

    static const struct
    {
        const char *name, *text;
        size_t marks[2]; /* The text line holding each note's mark. */
        size_t notes;
        litryn_layout_unit extent; /* The frame's own. */
        litryn_layout_unit least;  /* The balanced one: the frame's own where nothing balances. */
        size_t splits;             /* The notes split between the columns at it; SIZE_MAX where the
                                    * frame does not hold them. */
        size_t before;             /* The regions of the frame before it. */
    } cases[] = {
        {"a note in the first column",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\n\nn",
         {1},
         1,
         200,
         65,
         0,
         0},
        {"a short note whole, past the least height holding the lines",
         LINES3("a") "\\newline()" LINES3("b") "\n\nn\\newline()n",
         {2},
         1,
         200,
         105,
         0,
         0},
        {"a long note whole",
         "a\\newline()b\\newline()c\\newline()d\n\n" LINES3("n") "\\newline()n\\newline()n",
         {0},
         1,
         200,
         125,
         0,
         0},
        {"two notes",
         "a\\newline()b\\newline()c\\newline()d\\newline()e\\newline()f\n\nn\\newline()n\n\nm",
         {0, 5},
         2,
         200,
         105,
         0,
         0},
        {"a note no column holds",
         "a\\newline()b\\newline()c\\newline()d\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n") "\\newline()" LINES3("n"),
         {0},
         1,
         200,
         165,
         1,
         0},
        {"a note whole only at the frame's own height",
         "a\\newline()b\\newline()c\\newline()d\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n"),
         {0},
         1,
         205,
         205,
         0,
         0},
        {"a carry from the frame before",
         "a\n\n" LINES3("b") "\\newline()" LINES3("c") "\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n"),
         {0},
         1,
         100,
         85,
         0,
         2},
        {"a carry as high as a column",
         "a\n\n" LINES3("b") "\n\n" LINES3("n") "\\newline()" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()n\\newline()n",
         {0},
         1,
         100,
         85,
         0,
         2},
        {"a note that goes on past the frame",
         LINES3("a") "\\newline()" LINES3("b") "\n\n" LINES3("n") "\\newline()n\\newline()n",
         {5},
         1,
         100,
         100,
         SIZE_MAX,
         0},
        {"a carry and a note of the frame's own",
         "a\n\n" LINES3("b") "\\newline()c\\newline()c\n\n" LINES3("n") "\\newline()" LINES3(
             "n") "\\newline()" LINES3("n") "\n\nm",
         {0, 5},
         2,
         100,
         85,
         0,
         2},
    };

#undef LINES3

    const unsigned char balance[4] = {3, 1, 3, 1};
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        language l = {0};
        spacing p = {0};
        CHECK(prepare(&s, cases[k].text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(hyphenate(&s, &l));
        const size_t paragraphs = s.tv.paragraph_count;
        CHECK(paragraphs > cases[k].notes && paragraphs <= 4);
        const size_t text =
            paragraphs - cases[k].notes; /* Its paragraphs, the notes' after them. */
        const size_t first = cases[k].before;
        const litryn_paragraph_region full[4] = {{55, cases[k].extent},
                                                 {55, cases[k].extent},
                                                 {55, cases[k].extent},
                                                 {55, cases[k].extent}};
        litryn_paragraph_flow plain = {
            .regions = full, .region_count = first + 2, .vertical = region_height};
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 55);
        q.flow = &plain;
        litryn_paragraph_optimizer_report plain_report;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &plain_report, &v));
        size_t marks[2];
        for (size_t n = 0; n < cases[k].notes; ++n)
            marks[n] = litryn_paragraph_optimizer_line_at(v.result, cases[k].marks[n])
                           .selected.logical_start;
        litryn_text_notes notes;
        CHECK(footnotes(&notes, &s.tv, marks, cases[k].notes));
        litryn_paragraph_flow flow = plain;
        flow.notes = &notes;
        flow.note_count = cases[k].notes;
        flow.note_gap = 5;
        flow.balance = balance;
        q.flow = &flow;
        litryn_paragraph_optimizer_report balanced_report;
        litryn_paragraph_optimizer_view balanced;
        CHECK(optimize(&q, &balanced_report, &balanced));
        litryn_layout_unit least = cases[k].extent;
        size_t fewest = SIZE_MAX;
        for (litryn_layout_unit extent = 1; extent <= cases[k].extent; ++extent)
        {
            litryn_paragraph_region fixed[4];
            for (size_t r = 0; r < first + 2; ++r)
                fixed[r] = (litryn_paragraph_region){55, r < first ? cases[k].extent : extent};
            litryn_paragraph_flow oracle = flow;
            oracle.regions = fixed;
            oracle.balance = NULL;
            litryn_paragraph_optimizer_request o = q;
            o.flow = &oracle;
            litryn_paragraph_optimizer_report report;
            litryn_paragraph_optimizer_view w;
            CHECK(optimize(&o, &report, &w));
            bool in = true;
            size_t splits = 0;
            size_t paragraph = 0;
            size_t region = 0;
            for (size_t i = 0; i < w.line_count; ++i)
            {
                const litryn_paragraph_optimizer_line line =
                    litryn_paragraph_optimizer_line_at(w.result, i);
                in &= line.flow.region < first ||
                      (line.flow.region < first + 2 &&
                       line.flow.block_start + line.flow.above + line.flow.below <= extent);
                /* A note's line in another of the frame's columns than the one before it. */
                splits += line.selected.paragraph >= text && line.selected.paragraph == paragraph &&
                          region >= first && line.flow.region != region;
                paragraph = line.selected.paragraph;
                region = line.flow.region;
            }
            if (in && splits < fewest)
            {
                least = extent;
                fewest = splits;
            }
            if (extent == cases[k].least)
            {
                CHECK(same_lines(&w, &balanced) && same_areas(&w, &balanced));
            }
            litryn_paragraph_optimizer_destroy(report.result);
        }
        printf("footnotes balanced %s: %lld, %zu split, after %zu trials\n", cases[k].name,
               (long long)balanced.balance.extent, fewest, balanced_report.balance_trials);
        CHECK(least == cases[k].least && fewest == cases[k].splits);
        if (least == cases[k].extent)
            CHECK(!balanced.balance.region_count && !balanced.balance.extent);
        else
            CHECK(balanced.balance.region_count == 2 && balanced.balance.first_region == first &&
                  balanced.balance.extent == least);
        /* A trial for each height at which another line fits one of the two columns. */
        CHECK(balanced_report.balance_trials <= 2 * balanced.line_count);
        CHECK(differential(&q, true, false, NULL));
        litryn_paragraph_optimizer_destroy(balanced_report.result);
        litryn_paragraph_optimizer_destroy(plain_report.result);
        litryn_text_notes_destroy(&notes);
        cleanup(&s);
    }
    puts("PASS footnotes balanced: the least extent holding each column's text and footnote area "
         "with the fewest notes split, as composing at every extent finds it");
    return true;
}
