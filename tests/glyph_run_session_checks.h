#ifndef LITRYN_GLYPH_RUN_SESSION_CHECKS_H
#define LITRYN_GLYPH_RUN_SESSION_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits: glyph runs
 * (PUBLISHING "Run records and page views") and display runs ("Display runs") as a session's
 * edits make and take them. */

static bool open_run_session(session *t, size_t n, bool verify, litryn_stage_work *work)
{
    t->native = session_native;
    t->native.reuse_plans = true;
    t->native.publication_reuse =
        verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
    t->native.retention_allocator = litryn_allocator_system();
    t->native.update_sections = t->native.glyph_runs = true;
    t->native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t->native.work = work;
    /* The first two pages exact, as a view shows them. */
    t->native.exact_from = 0;
    t->native.exact_pages = 2;
    t->policy = session_policy();
    t->policy.native = &t->native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t->memory), 8, &t->policy,
                                                  source, n, NULL, 0, NULL, &t->s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
          t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
    return true;
}

static bool edit_run_session(session *t, litryn_editor_source_change change,
                             litryn_stage_work *work)
{
    *work = (litryn_stage_work){0};
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = t->report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK &&
          t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
    CHECK(!work->runs_rederived && !work->runs_redone);
    return true;
}

/* The first capture stops at two pages. Completing the others supplies their runs to the next
 * edit. Splitting one paragraph moves the following pages, without rebuilding their records. */
static bool completed_pages_keep_their_runs(void)
{
    for (size_t trial = 0; trial < 2; ++trial)
    {
        size_t n = (size_t)snprintf(source, CAP,
                                    "\\document(orphans: 1, widows: 1)\n"
                                    "\\paginate(body,margin:0.75in){");
        for (size_t p = 0; p < 120; ++p)
        {
            n += (size_t)snprintf(
                source + n, CAP - n,
                "Paragraph %zu of the body has enough words to wrap across several "
                "lines of its generated page, and then a few more words.\n\n",
                p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
        session t = {0};
        litryn_stage_work work = {0};
        CHECK(n < CAP && open_run_session(&t, n, trial != 0, &work));
        size_t pending[4], pages[8];
        CHECK(reuse_tuple(t.s, "pendingPages", pending, 4) == 4 && pending[0] > 2);
        t.native.exact_pages = 0;
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK &&
              reuse_tuple(t.s, "pageReuse", pages, 8) == 8 && pages[7] &&
              reuse_tuple(t.s, "pendingPages", pending, 4) == 4 && !pending[0]);
        const size_t start = offset_of(t.s, "Paragraph 4 of the body");
        CHECK(start != SIZE_MAX);
        const size_t at = start + strlen("Paragraph 4");
        CHECK(edit_run_session(&t, (litryn_editor_source_change){at, at + 1, "\n\n", 2}, &work));
        /* The driver's replacement includes the retained neighbour at the join,
         * as well as a new record for each half of the split. */
        if (!work.runs_made || work.runs_made > 3)
        {
            fprintf(stderr, "a split after completion visited %zu runs\n", work.runs_made);
        }
        CHECK(work.runs_made && work.runs_made <= 3 && equals_cold(t.s, &t.report));
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS splitting a paragraph after completion makes only its own runs");
    return true;
}

/* One run crosses several pages. A page may keep its lines when another
 * page changes the same run's paint, or no longer has any of its lines. */
static bool partial_run_paint(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(orphans: 1, widows: 1)\n"
                                "\\paginate(s, width: 4in, height: 2in, margin: 0.3in){"
                                "\\color(red){First}\\newline ");
    for (size_t i = 1; i < 44; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Line %zu\\newline ", i);
    }
    n += (size_t)snprintf(source + n, CAP - n,
                          "\\format(text-stroke: (width: 0.5pt, paint: blue)){Last}.}\n");
    session t[3] = {0};
    CHECK(n < CAP && open_three(t, source, n, true));
    CHECK(t[0].report.status == LITRYN_OK);
    CHECK(edit_all(t, 3, "blue", "red", "stroke at the far end of a shared run"));
    CHECK(edit_all(t, 3, "\\color(red)", "\\color(blue)", "fill at the near end"));
    CHECK(edit_all(t, 3, "Line 19", "\\color(red){Line 19}", "new fill in the middle"));
    CHECK(edit_all(t, 3, "Line 7", "\\underline{Line 7}", "a rule above the middle"));
    CHECK(edit_all(t, 3, "Line 38", "\\strike{Line 38}", "a rule on a later page"));
    CHECK(edit_all(t, 3, "\\underline{Line 7}",
                   "\\format(overline: (width: 1pt, paint: blue, dash: [2pt, 1pt])){Line 7}",
                   "a dashed rule at the same bytes"));
    CHECK(edit_all(t, 3, "2pt, 1pt", "3pt, 1pt", "new dashes at the same index"));
    CHECK(edit_all(t, 3, "\\strike{Line 38}", "Line 38", "last rule on a page removed"));
    CHECK(edit_all(t, 3, "Line 24\\newline ", "Line 24\n\n", "a run divided between two pages"));
    CHECK(edit_all(t, 3, "Line 24\n\n", "Line 24\\newline ", "the run joined again"));
    CHECK(edit_all(t, 3, "\\color(blue)", "\\color(\\linear-gradient([red,blue]))",
                   "a gradient at the start of a run"));
    CHECK(edit_all(t, 3, "[red,blue]", "[blue,red]", "different stops at the same gradient index"));
    CHECK(edit_all(t, 3, "Line 19", "Line nineteen", "another edit beside a gradient"));
    CHECK(close_three(t));
    return true;
}

/* Every paragraph has a marker, but only two pages are exact, and the last
 * one after an edit there. A pending marker cannot occupy a cell in the
 * current editing index. */
static bool cells_follow_the_exact_lines(void)
{
    size_t reserved = 0;
    for (size_t count = 400; count <= 800; count *= 2)
    {
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(s){\\blankline");
        static const char more[] = "\n\n\\blankline";
        for (size_t i = 1; i < count; ++i)
        {
            CHECK(n + sizeof(more) < CAP);
            memcpy(source + n, more, sizeof(more) - 1);
            n += sizeof(more) - 1;
        }
        source[n] = '}';
        litryn_stage_work work = {0};
        session t = {0};
        CHECK(open_run_session(&t, n + 1, true, &work));
        CHECK(work.reserved_cells && work.reserved_cells < count);
        CHECK(!reserved || reserved == work.reserved_cells);
        reserved = work.reserved_cells;
        CHECK(edit_run_session(&t, (litryn_editor_source_change){n, n, more, sizeof(more) - 1},
                               &work));
        CHECK(work.reserved_cells <= reserved + reserved / 2);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS pending blank paragraphs leave caret cell storage unchanged");
    return true;
}

/* The capacity check skips a run only when the current paragraph
 * rules out a hard break. The full capture reads every cluster. */
static bool hard_breaks_bound_their_cells(void)
{
    static const char *const text[] = {"first second", "first\\newline()second",
                                       "first\\newline()\\newline()second"};
    for (size_t i = 0; i < sizeof(text) / sizeof(*text); ++i)
    {
        /* Keeping a second paragraph exercises incremental and full capture together. */
        const size_t n =
            (size_t)snprintf(source, CAP, "\\paginate(s){%s\n\nUnchanged text.}", text[i]);
        litryn_stage_work work = {0};
        session t = {0};
        CHECK(open_run_session(&t, n, true, &work));
        CHECK(work.break_clusters > 0);
        const size_t at = strlen("\\paginate(s){fi");
        CHECK(edit_run_session(&t, (litryn_editor_source_change){at, at, "x", 1}, &work));
        CHECK(i ? work.break_clusters > 0 : work.break_clusters == 0);
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS run lines bound caret storage with zero, one and adjacent hard breaks");
    return true;
}

/* Identical paragraphs: each holds its own lines' origins, so every glyph run has its own id. A
 * letter in one twin, then taken back so that it is a twin again, then a letter in another, each
 * walks the runs near the edit only (no walk found over every line, none made whole) and takes
 * every other twin's runs: the glyph geometry's counts are the same with 60 twins and with 180.
 * A verifying session compares every run taken with one made. */
static bool twins_keep_their_runs(void)
{
    static const char twin[] = "Twin words repeat here and every twin sets the same lines, the "
                               "same breaks and the same glyphs as each other twin in the story, "
                               "so its plan is found by its key wherever it stands.";
    static const size_t counts[] = {60, 180};
    litryn_stage_count made[2][3] = {{{0}}};
    for (size_t run = 0; run < 4; ++run)
    {
        const size_t l = run / 2;
        const bool verify = run % 2;
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(s,margin:0.75in){");
        const size_t head = n;
        for (size_t p = 0; p < counts[l]; ++p)
            n += (size_t)snprintf(source + n, CAP - n, "%s\n\n", twin);
        n += (size_t)snprintf(source + n, CAP - n, "End.}\n");
        litryn_stage_work work = {0};
        session t = {0};
        CHECK(open_run_session(&t, n, verify, &work));
        /* The end of twin 3, then of twin 6. */
        const size_t ends[3] = {head + 4 * (sizeof(twin) + 1) - 2,
                                head + 4 * (sizeof(twin) + 1) - 2,
                                head + 7 * (sizeof(twin) + 1) - 2};
        static const char *const typed[3][2] = {{"", "x"}, {"x", ""}, {"", "y"}};
        for (size_t e = 0; e < 3; ++e)
        {
            const litryn_editor_source_change change = {ends[e], ends[e] + strlen(typed[e][0]),
                                                        typed[e][1], strlen(typed[e][1])};
            CHECK(edit_run_session(&t, change, &work));
            if (!verify)
                made[l][e] = work.stage[LITRYN_STAGE_GLYPH_GEOMETRY];
        }
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    for (size_t e = 0; e < 3; ++e)
        CHECK(made[0][e].made == made[1][e].made && made[0][e].compared == made[1][e].compared);
    puts("PASS identical paragraphs keep their own runs: an edit in one twin walks near it and "
         "takes the others, verified, at 60 and 180 twins alike");
    return true;
}

/* A deletion can replace lines with none. The driver still needs the old range, both
 * before a kept suffix and at the end with no following run to name. Every page is made, as only
 * the lines of those have runs. */
static bool deleted_lines_leave_their_runs(void)
{
    static const char paragraph[] = "\n\n\\blankline";
    for (size_t trial = 0; trial < 2; ++trial)
    {
        const bool verify = trial != 0;
        size_t n = (size_t)snprintf(source, CAP, "\\paginate(body){Start.");
        const size_t first = n;
        for (size_t i = 0; i < 180; ++i)
            n += (size_t)snprintf(source + n, CAP - n, "%s", paragraph);
        n += (size_t)snprintf(source + n, CAP - n, "}");
        litryn_stage_work work = {0};
        session t = {0};
        CHECK(open_run_session(&t, n, verify, &work));
        t.native.exact_pages = 0;
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);

        const size_t starts[] = {179, 150, 40};
        const size_t counts[] = {1, 29, 12};
        for (size_t e = 0; e < 3; ++e)
        {
            const size_t at = first + starts[e] * (sizeof(paragraph) - 1);
            const litryn_editor_source_change change = {
                at, at + counts[e] * (sizeof(paragraph) - 1), "", 0};
            CHECK(edit_run_session(&t, change, &work));
        }
        CHECK(equals_cold(t.s, &t.report));
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    puts("PASS removed lines leave the glyph run sequence without a whole walk");
    return true;
}

/* One paragraph of about 300 lines and one of about 900: a letter near its start makes again
 * the runs near the letter only, the rest of the paragraph's taken (no walk found over every line,
 * none made whole), so glyph geometry makes as many runs at both lengths; a verifying session at
 * the shorter compares every run taken with one made. The first letter's search is from the
 * paragraph's start, and the second's may resume a tolerance pass the first did not select. */
static bool long_paragraph_takes_its_runs(void)
{
    static const char *const words[] = {"harbour", "nets", "at",    "quiet", "responsibility",
                                        "gulls",   "a",    "boats", "early", "interpretation"};
    static const size_t lines[] = {300, 900};
    size_t made[2] = {0};
    for (size_t run = 0; run < 3; ++run)
    {
        /* On at both lengths, then verified at the shorter. */
        const size_t l = run == 1;
        const bool verify = run == 2;
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify,"
            "hyphenate:true)\n\\document(style: basic)\n\\paginate(s,margin:0.75in){");
        const size_t head = n;
        /* Words in no period, as prose: a periodic text breaks as well shifted by a word. */
        litryn_u64 x = 88172645463325252u;
        for (size_t i = 0; i < lines[l] * 15 && n < CAP; ++i)
        {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            n += (size_t)snprintf(source + n, CAP - n, "%s%s", i ? " " : "", words[x % 10]);
        }
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, ".}\n");
        CHECK(n < CAP - 1);
        litryn_stage_work work = {0};
        session t = {0};
        CHECK(open_run_session(&t, n, verify, &work));
        /* Three letters in its second line's words, each a publication. */
        for (size_t e = 0; e < 3; ++e)
        {
            const size_t at = head + 120;
            const litryn_editor_source_change change = {at, at, "q", 1};
            CHECK(edit_run_session(&t, change, &work));
        }
        if (!verify)
        {
            made[l] = work.runs_made;
        }
        session_close(&t);
        CHECK(!t.memory.live_count && !t.memory.metadata_error);
    }
    CHECK(made[0] && made[0] <= 2 && made[0] == made[1]);
    puts("PASS a letter near the start of a 900-line paragraph makes the runs near it only, as in "
         "a 300-line one, verified");
    return true;
}

/* Two pages in view, a footnote on every paragraph: a note taken away and put back moves every
 * later body, some to where another's lines were, on pages nobody builds. Verify holds each run
 * there, as those in view, to the lines standing in its place. */
static bool runs_out_of_view_follow_their_lines(void)
{
    static const char *const notes[] = {"Seen from the shore.", "The same words again.",
                                        "Counted twice that year.", "The same words again."};
    size_t at[60];
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(s,margin:0.75in){");
    for (size_t p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sParagraph %zu has a few words",
                              p ? "\n\n" : "", p);
        at[p] = n;
        n += (size_t)snprintf(source + n, CAP - n, "\\footnote{%s} and ends.", notes[p % 4]);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    litryn_stage_work work = {0};
    session t = {0};
    CHECK(open_run_session(&t, n, true, &work));
    for (size_t p = 1; p < 9; ++p)
    {
        char note[64];
        const size_t length = (size_t)snprintf(note, sizeof(note), "\\footnote{%s}", notes[p % 4]);
        CHECK(edit_run_session(&t, (litryn_editor_source_change){at[p], at[p] + length, "", 0},
                               &work));
        CHECK(
            edit_run_session(&t, (litryn_editor_source_change){at[p], at[p], note, length}, &work));
        /* Away again with a paragraph more before it, and both as they were. */
        CHECK(edit_run_session(&t, (litryn_editor_source_change){at[p], at[p] + length, "\n\n", 2},
                               &work));
        CHECK(edit_run_session(&t, (litryn_editor_source_change){at[p], at[p] + 2, note, length},
                               &work));
    }
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    puts("PASS runs on pages out of view follow their lines when notes leave and return, verified");
    return true;
}

/* A paragraph inserted moves every later line: each page's paint is cut at its lines (kind 5),
 * and a moved line's unit, and the rest after it, are sent as the host's units holding those very
 * bytes, so only what changed travels. The transport verifies every reference against the
 * sections it sent before. The display carries the moved lines, referencing their records
 * unbuilt. */
static bool moved_lines_keep_their_paint_units(void)
{
    session t = {0};
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 40; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    t.native.glyph_runs = true; /* The editor's paint: lines of glyph run text. */
    t.native.queries =
        LITRYN_PUBLICATION_QUERIES_ELSEWHERE; /* The worker's indexes: the host answers queries. */
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    litryn_editor_section_transport transport;
    CHECK(litryn_editor_section_transport_init(&transport, litryn_allocator_system()) == LITRYN_OK);
    transport.verify = true;
    litryn_vector host = {0};
    CHECK(sections_sent(t.s, &t.report, &transport, &host));
    CHECK(session_edit(&t, offset_of(t.s, "Paragraph 3 "), offset_of(t.s, "Paragraph 3 "),
                       "A paragraph inserted.\n\n"));
    CHECK(sections_sent(t.s, &t.report, &transport, &host));
    litryn_live_snapshot snap;
    litryn_vector now = {0};
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snapshot_whole(&snap, &now));
    size_t paint[2] = {0, 0}; /* Bytes of kind 1 and of kind 5. */
    size_t lines = 0;
    for (unsigned kind = 1; kind <= 5; kind += 4)
    {
        litryn_vector units = {0};
        CHECK(kind_units(&now, kind, &units));
        const size_t *u = units.data;
        for (size_t k = 0; k < units.length / 2; ++k)
        {
            paint[kind == 5] += u[2 * k + 1] - u[2 * k];
            lines += kind == 5;
        }
        litryn_vector_destroy(&units);
    }
    /* Most lines moved, each the unit holding its bytes before: of their text only the new
     * paragraph's is sent, and besides it the moved pages' leads, which hold their lines'
     * headers (their new places). */
    const size_t *sent = transport.literal_bytes;
    CHECK(lines > 60 && transport.literal_units[5] * 10 < lines);
    CHECK(sent[5] * 10 < paint[1] && (sent[1] + sent[5]) * 4 < paint[0] + paint[1]);
    litryn_editor_section_transport_destroy(&transport);
    litryn_vector_destroy(&host);
    /* Pages, matched pages, pages whose records were taken, and lines carried from the
     * previous display by their origins: most of the moved lines. */
    size_t pages[4] = {0};
    CHECK(reuse_tuple(t.s, "pageReuse", pages, 4) == 4);
    CHECK(pages[3] * 2 > lines);
    /* The moved lines' inspection regions and editing cells are ranges of the last capture's,
     * proved by their extents and line boxes: few are read one by one. */
    litryn_inspection_view iv;
    litryn_inspection_work iw;
    litryn_native_edit_view ev;
    CHECK(snap.inspection && litryn_native_inspection_get(snap.inspection, &iv, &iw) == LITRYN_OK &&
          iv.checked_regions * 4 < iv.region_count);
    CHECK(snap.interaction && litryn_native_edit_get(snap.interaction, &ev) == LITRYN_OK &&
          ev.checked_cells * 4 < ev.count);
    litryn_vector_destroy(&now);
    session_close(&t);
    puts("PASS a paragraph inserted keeps every moved line's paint unit");
    return true;
}

/* A no-break space is set with the space's glyph and holds a byte more: a line that looks as it
 * did, its text other, has records of its own. The last two steps change no length: each space of
 * a line for the other's, in one edit. */
static bool other_text_under_the_same_glyphs(void)
{
    static const char *const steps[][2] = {{"one two three", "one\xC2\xA0two three"},
                                           {"{\\space | b}", "{ | b}"},
                                           {"\xC2\xA0two three", " two\xC2\xA0three"},
                                           {"two\xC2\xA0three", "two three"},
                                           {"{ | b}", "{\\space | b}"},
                                           {"six\xC2\xA0seven eight", "six seven\xC2\xA0"
                                                                      "eight"},
                                           {"six seven\xC2\xA0", "six\xC2\xA0seven "}};
    static const char text[] =
        "\\paginate(s){First of the words, one two three and more.\n\n"
        "\\table{\\row{\\space | b}}\n\nFour five six\xC2\xA0seven eight.\n\n"
        "Last of them.}\n";
    for (int worker = 0; worker < 2; ++worker)
    {
        session t[3];
        CHECK(open_three(t, text, sizeof(text) - 1, worker != 0));
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i)
        {
            CHECK(edit_all(t, 3, steps[i][0], steps[i][1], "other text under the same glyphs"));
        }
        CHECK(close_three(t));
    }
    puts("PASS a line set with the same glyphs over other text has records of its own");
    return true;
}

#endif
