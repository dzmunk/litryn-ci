#ifndef LITRYN_RESUMED_SEARCH_SESSION_CHECKS_H
#define LITRYN_RESUMED_SEARCH_SESSION_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits: a paragraph's
 * resumed search (PARAGRAPH_OPTIMIZATION "Resumed search") as a session's edits make it. */

/* A letter typed near the start of a paragraph set with protrusion moves its paths' totals. By one
 * offset for every state of the frontier at a later checkpoint, the search converges there on the
 * last one; by offsets that differ by state, line counts among them, it converges where the state
 * the last selection crosses from is least by its total and its kept cost to go, and searches on to
 * the paragraph's end where another is, the layout changing as far as that (PARAGRAPH_OPTIMIZATION
 * "Cost to go"). Past a convergence by cost to go the kept frontiers' totals but the selection's
 * are another search's, so a letter typed there resumes from no checkpoint past the first letter:
 * taking those totals as its own, it would set another layout than a cold build does. Under verify,
 * each letter lays the paragraph out as a cold build does, its search from the start found with
 * every checkpoint the resumed one kept. */
static bool paths_moved_apart_converge_by_cost_to_go(void)
{
    static const char *const words[] = {
        "a",    "at",    "boats",         "early", "gulls", "harbour", "interpretation",
        "nets", "quiet", "responsibility"};

    /* Each seed's words, whether its paragraph drops a capital, how its first letter's search
     * converges, and whether a checkpoint the first letter searched stands between "Marker" and
     * "Final". Seed 51's letter moves its states' line counts apart, by more than one offset:
     * they are totals as scores are, and cost to go converges some checkpoints on; with a drop
     * cap, whose lines' measures read their count, the paragraph keeps no search and none
     * converges. */
    static const struct
    {
        litryn_u32 seed;
        bool drop_cap;
        size_t by_offset, by_cost;
        bool searched_before_final;
    } cases[] = {{6, false, 0, 0, false},
                 {2, false, 1, 0, false},
                 {8, false, 0, 1, false},
                 {51, false, 0, 1, true},
                 {51, true, 0, 0, false}};

    for (size_t ci = 0; ci < sizeof(cases) / sizeof(*cases); ++ci)
    {
        const litryn_u32 seed = cases[ci].seed;
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify,"
            "hyphenate:true,protrusion:true%s)\n\\document(style: basic)\n"
            "\\paginate(s,margin:0.75in){",
            cases[ci].drop_cap ? ",drop-cap:2" : "");
        litryn_u32 x = seed;
        for (size_t i = 0; i < 600 && n < CAP; ++i)
        {
            x = (x * 1103515245u + 12345u) & 0x7fffffffu;
            n += (size_t)snprintf(source + n, CAP - n, "%s%s", i ? " " : "",
                                  i == 20    ? "Marker"
                                  : i == 560 ? "Final"
                                             : words[(x >> 16) % 10]);
        }
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, ".}\n");
        CHECK(n < CAP);
        session t = {0};
        litryn_stage_work work = {0};
        t.native = session_native;
        t.native.reuse_plans = true;
        t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
        t.native.work = &work;
        t.native.retention_allocator = litryn_allocator_system();
        t.policy = session_policy();
        t.policy.native = &t.native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                      source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        work = (litryn_stage_work){0};
        const size_t at = offset_of(t.s, "Marker");
        CHECK(session_edit(&t, at, at, "Z"));
        /* Converged, the search takes the kept states past the checkpoint. */
        CHECK(work.converged_by_offset == cases[ci].by_offset &&
              work.converged_by_cost == cases[ci].by_cost);
        CHECK((work.stage[LITRYN_STAGE_COMPOSER].copied != 0) ==
              (cases[ci].by_offset || cases[ci].by_cost));
        if (cases[ci].by_cost)
        {
            /* Every checkpoint before "Final" is past the first letter's convergence or before
             * "Marker", where no search keeps one, but those the first letter searched. */
            work = (litryn_stage_work){0};
            const size_t end = offset_of(t.s, "Final");
            CHECK(session_edit(&t, end, end, "Y"));
            CHECK((work.stage[LITRYN_STAGE_COMPOSER].copied != 0) ==
                  cases[ci].searched_before_final);
        }
        session_close(&t);
    }
    puts("PASS a letter that moves a paragraph's paths or line counts apart converges by cost to "
         "go or searches on, as cold; alike, by one offset; one past a convergence by cost to go "
         "resumes before it; a drop cap's paragraph keeps no search");
    return true;
}

/* A letter after which a paragraph is better set otherwise to its end (a phase shift) leaves
 * another state than the one the last selection crosses from least at the next checkpoints, by
 * its total and its kept cost to go: the search composes that state's kept least completion, one
 * line at a time, and converges there (PARAGRAPH_OPTIMIZATION "Least completions"). In `sentences`
 * sentences, numbered so that no two are equal, the first two of three letters typed in the second
 * converge by cost to go and the third so. Where they are `equal` and do not hyphenate, two of a
 * checkpoint's states come out alike: that tie refuses the second letter there, and it converges
 * by cost to go at a later one. Under verify each letter lays the paragraph out as a cold build
 * does, and so does a letter typed near the paragraph's end after them. */
static bool phase_shifts_converge(size_t sentences, bool equal)
{
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify,"
        "hyphenate:%s,glyph-scaling:(min:99%%,max:101%%),protrusion:true)\n"
        "\\document(style: basic)\n"
        "\\paginate(s,margin:(top:0.75in,right:1in,bottom:0.75in,left:1in)){",
        equal ? "false" : "true");
    for (size_t i = 0; i < sentences && n < CAP; ++i)
    {
        if (i < 4 || !equal)
        {
            n += (size_t)snprintf(source + n, CAP - n, "Sentence %zu. ", i);
        }
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0,
                              "Typography begins with words and spaces. A paragraph can choose its "
                              "lines together so that a short word on one line leaves more room "
                              "for the next sentence. The native engine measures every glyph from "
                              "the supplied font. ");
    }
    n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "Final.}\n");
    CHECK(n < CAP);
    session t = {0};
    litryn_stage_work work = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.work = &work;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    for (size_t e = 0; e < 3; ++e)
    {
        work = (litryn_stage_work){0};
        const size_t at = offset_of(t.s, "2. Typography");
        CHECK(at != SIZE_MAX && session_edit(&t, at, at, "Z"));
        CHECK(equal   ? e != 1 || (work.converged_by_cost && work.convergence_ties)
              : e < 2 ? work.converged_by_cost == 1 && !work.converged_by_completion
                      : !work.converged_by_cost && work.converged_by_completion == 1);
    }
    /* Past it the kept frontiers' totals but the selection's are another search's: a letter there
     * resumes before the first letter. */
    const size_t end = offset_of(t.s, "Final");
    CHECK(session_edit(&t, end, end, "Y"));
    session_close(&t);
    return true;
}

static bool phase_shifts_converge_by_least_completion(void)
{
    CHECK(phase_shifts_converge(130, false) && phase_shifts_converge(80, true));
    puts("PASS a letter that sets a paragraph otherwise to its end converges by another state's "
         "least completion, as cold, and past a tie by the next that is least alone");
    return true;
}

/* A change that leaves a paragraph's length as it was, in a long paragraph after another one: the
 * search resumed from the last one converges on it only past the change, wherever in the text the
 * paragraph starts (PARAGRAPH_OPTIMIZATION "Resumed search"). A page count between two of its
 * checkpoints reads 1 in the first page pass and 2 in the next, and a word there made strong moves
 * the breaks after it. Every session equals a cold one, the one without the verify control too. */
static bool equal_lengths_converge_past_their_change(void)
{
    static const char *const words[] = {
        "a",     "afternoon", "boats", "early",       "fjord",     "harbour", "interpretation",
        "light", "nets",      "of",    "office",      "paragraph", "quiet",   "responsibility",
        "stone", "the",       "tide",  "typesetting", "water",     "waffle"};

    enum
    {
        FIRST = 40, /* Words of the first paragraph. */
        WORDS = 800,
        COUNT = 236, /* The word a page count stands for. */
        STRONG = 239
    };

    for (int counted = 0; counted < 2; ++counted)
    {
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify,"
            "hyphenate:true)\n\\document(style: basic)\n\\paginate(s,margin:0.9in){");
        litryn_u32 x = 1;
        size_t at = 0;
        size_t length = 0;
        for (size_t i = 0; i < WORDS && n < CAP; ++i)
        {
            x = (x * 1103515245u + 12345u) & 0x7fffffffu;
            const char *const word = counted && i == COUNT
                                         ? "\\page-count"
                                         : words[(x >> 16) % (sizeof(words) / sizeof(*words))];
            n += (size_t)snprintf(source + n, CAP - n, "%s", !i ? "" : i == FIRST ? ".\n\n" : " ");
            if (i == STRONG)
            {
                at = n;
                length = strlen(word);
            }
            n += n < CAP ? (size_t)snprintf(source + n, CAP - n, "%s", word) : 0;
        }
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, ".}\n");
        CHECK(n < CAP && at);
        char word[32];
        char strong[48];
        CHECK(length < sizeof(word));
        memcpy(word, source + at, length);
        word[length] = 0;
        snprintf(strong, sizeof(strong), "\\strong{%s}", word);
        session t[3];
        CHECK(open_three(t, source, n, false));
        for (size_t i = 0; i < 3; ++i)
        {
            if (counted)
            {
                CHECK(equals_cold(t[i].s, &t[i].report));
                continue;
            }
            CHECK(session_edit(&t[i], at, at + length, strong));
            CHECK(session_edit(&t[i], at, at + strlen(strong), word));
        }
        CHECK(close_three(t));
    }
    puts("PASS a page count's digit and a word made strong in a long paragraph after another one "
         "set its lines as cold");
    return true;
}

/* A folded group's member (PARAGRAPH_OPTIMIZATION "Cost to go") has its expanded state's cost to go
 * and its own edge to the paragraph's end, whatever that overflows by. Its least completion goes on
 * as the expanded state's: words typed near a paragraph's end and taken out again, the search
 * converges by such a completion, and sets the last word on a line of its own as a cold build does,
 * not over the margin on the line before. */
static bool folded_completions_go_on_as_their_group(void)
{
    static const char text[] =
        "The tide tide a or office of harbour fjord the responsibility responsibility tide "
        "cafe light a interpretation river or of boats paragraph field and typesetting and a "
        "harbour quiet tide the interpretation cafe responsibility naive fjord boats naive and "
        "fjord stone quiet and mill afternoon water the office typesetting river waffle office "
        "waffle of naive light paragraph a paragraph harbour cafe of naivex the light stone "
        "afternoon responsibility water and typesetting tide fjord tide and and quiet tide "
        "between stone cafe office stone between light boats a light stone mill harbour "
        "typesetting waffle waffle fjord responsibility mill river or tide river waffle boats "
        "naive cafe of mill of field water light cafe responsibility typesetting fjord "
        "paragraph interpretation boats typesetting.";
    const size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", "
        "align: justify, hyphenate: true)\n\\document(style: basic)\n"
        "\\paginate(text, margin: 0.9in, columns: 2){\nA.\n\n%s\n\nThe last words.\n}\n",
        text);
    CHECK(n < CAP);
    session t = {0};
    litryn_stage_work work = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.work = &work;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);

    static const struct
    {
        const char *before, *text;
    } edits[] = {{" typesetting river", " quiet waffle"},
                 {" interpretation boats typesetting.", "\n\nThe"},
                 {" stone mill harbour", " stone the stone"}};

    size_t at = 0;
    for (size_t i = 0; i < 3; ++i)
    {
        at = offset_of(t.s, edits[i].before);
        CHECK(at != SIZE_MAX && session_edit(&t, at, at, edits[i].text));
    }
    work = (litryn_stage_work){0};
    CHECK(session_edit(&t, at, at + strlen(edits[2].text), ""));
    CHECK(work.converged_by_completion == 1);
    session_close(&t);
    puts("PASS a folded state's least completion goes on as its group's, as cold");
    return true;
}

/* EB Garamond sets the ffi of "office" as one glyph, which a hyphen may part: the line after it
 * begins with letters only that hyphen's patch sets, and no line begins there without it. A state
 * of a kept frontier ending such a line is composed again from the state before it, or the search
 * resumes further back (PARAGRAPH_OPTIMIZATION "Resumed search"): a word taken out at the end of a
 * long paragraph of such words, and typed again, sets its lines as cold. */
static bool lines_begun_inside_a_ligature_resume(void)
{
    static const char *const words[] = {
        "a",      "afternoon",      "fjord", "interpretation", "mill",
        "office", "responsibility", "the",   "typesetting",    "waffle"};

    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    for (litryn_u32 seed = 1; seed <= 3; ++seed)
    {
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic, font-family: \"EB Garamond\", language: \"en-us\", align: justify, "
            "hyphenate: true)\n\\document(style: basic)\n\\paginate(s, columns: 2){");
        litryn_u32 x = seed;
        for (size_t i = 0; i < 150 && n < CAP; ++i)
        {
            x = (x * 1103515245u + 12345u) & 0x7fffffffu;
            n += (size_t)snprintf(source + n, CAP - n, "%s ",
                                  words[(x >> 16) % (sizeof(words) / sizeof(*words))]);
        }
        const size_t at = n;
        n += n < CAP ? (size_t)snprintf(source + n, CAP - n, "Final.}\n") : 0;
        CHECK(n < CAP);
        session t[3];
        CHECK(open_three(t, source, n, false));
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(session_edit(&t[i], at, at + 5, ""));
            CHECK(session_edit(&t[i], at, at, "Final"));
        }
        CHECK(close_three(t));
    }
    session_families_close(faces);
    puts("PASS a word at the end of a paragraph whose lines begin inside a ligature sets it as "
         "cold");
    return true;
}

/* A long paragraph set with protrusion whose font joins letters, with words of Hebrew and numbers
 * among its English: every line's edges hang by what stands there, a joined cluster or the end of
 * a word against the paragraph's direction (PARAGRAPH_OPTIMIZATION "A line from its two ends").
 * Letters, words, spaces and paragraph breaks put in and taken out at random places set its lines
 * as cold, the paragraph from left to right and from right to left. A publication composes fewer
 * lines to know what they hold than the text has words, those from the rest of a broken word to
 * the hyphen of another; without plan reuse, which composes the text twice, twice as many. */
static bool joined_letters_and_embedded_words_hang_as_cold(void)
{
    static const char *const words[] = {"a",
                                        "office",
                                        "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d",
                                        "fjord,",
                                        "waffle",
                                        "the",
                                        "responsibility",
                                        "\xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d.",
                                        "first",
                                        "1984",
                                        "\xe2\x80\x9c"
                                        "final\xe2\x80\x9d",
                                        "typesetting."};

    enum
    {
        WORDS = sizeof(words) / sizeof(*words),
        COUNT = 160,
        EDITS = 10
    };

    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    for (litryn_u32 seed = 1; seed <= 2; ++seed)
    {
        size_t at[COUNT + EDITS + 2];
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic, font-family: [\"EB Garamond\", \"Tinos\"], language: \"en-us\", "
            "direction: %s, align: justify, hyphenate: true, protrusion: true, "
            "glyph-scaling: (min: 99%%, max: 101%%))\n\\document(style: basic)\n"
            "\\paginate(s, margin: 1in){",
            seed == 1 ? "ltr" : "rtl");
        litryn_u32 x = seed;
        size_t count = 0;
        for (; count < COUNT && n < CAP; ++count)
        {
            x = (x * 1103515245u + 12345u) & 0x7fffffffu;
            at[count] = utf16_units((const unsigned char *)source, n);
            n += (size_t)snprintf(source + n, CAP - n, "%s ", words[(x >> 16) % WORDS]);
        }
        at[count] = utf16_units((const unsigned char *)source, n);
        n += n < CAP ? (size_t)snprintf(source + n, CAP - n, "Final.}\n") : 0;
        CHECK(n < CAP);
        session t[3];
        CHECK(open_three(t, source, n, false));
        for (size_t e = 0; e < EDITS; ++e)
        {
            /* A word, a letter or a paragraph break put before a word, or that word taken out. */
            x = (x * 1103515245u + 12345u) & 0x7fffffffu;
            const size_t word = 1 + (x >> 16) % (count - 1);
            x = (x * 1103515245u + 12345u) & 0x7fffffffu;
            const char *const put = words[(x >> 16) % WORDS];
            char text[32] = "";
            size_t cut = 0;
            if (e % 4 == 0)
            {
                snprintf(text, sizeof(text), "%s ", put);
            }
            else if (e % 4 == 1)
            {
                snprintf(text, sizeof(text), "f");
            }
            else if (e % 4 == 2)
            {
                cut = at[word + 1] - at[word];
            }
            else
            {
                snprintf(text, sizeof(text), "\n\n");
            }
            for (size_t i = 0; i < 3; ++i)
            {
                CHECK(session_edit(&t[i], at[word], at[word] + cut, text));
            }
            const size_t put_length = utf16_units((const unsigned char *)text, strlen(text));
            if (cut)
            {
                --count;
                memmove(&at[word], &at[word + 1], (count + 1 - word) * sizeof(*at));
            }
            for (size_t i = cut ? word : word + 1; i <= count; ++i)
            {
                at[i] = at[i] + put_length - cut;
            }
        }
        for (size_t i = 0; i < 3; ++i)
        {
            const size_t most = (size_t)COUNT * (EDITS + 1) * (i == 2 ? 2 : 1);
            if (t[i].work.exact_lines >= most)
            {
                fprintf(stderr, "seed %u, session %zu: %zu lines composed to know them\n", seed, i,
                        t[i].work.exact_lines);
            }
            CHECK(t[i].work.exact_lines < most);
        }
        CHECK(close_three(t));
    }
    session_families_close(faces);
    puts("PASS joined letters and words against their paragraph's direction hang at its lines' "
         "edges as cold after random edits");
    return true;
}

#endif
