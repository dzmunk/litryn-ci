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

    /* Each seed's words, whether its paragraph drops a capital, and how its first letter's search
     * converges. Seed 51's letter moves its states' line counts apart, by more than one offset:
     * they are totals as scores are, and cost to go converges some checkpoints on. Seed 136's does
     * so past the lines beside a drop cap, whose measures read their count: there another state's
     * completion is the least. */
    static const struct
    {
        litryn_u32 seed;
        bool drop_cap;
        size_t by_offset, by_cost, by_completion;
    } cases[] = {{6, false, 0, 0, 0},
                 {2, false, 1, 0, 0},
                 {8, false, 0, 1, 0},
                 {51, false, 0, 1, 0},
                 {136, true, 0, 0, 1}};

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
              work.converged_by_cost == cases[ci].by_cost &&
              work.converged_by_completion == cases[ci].by_completion);
        CHECK(work.stage[LITRYN_STAGE_COMPOSER].copied ||
              !(cases[ci].by_offset || cases[ci].by_cost));
        if (cases[ci].by_cost)
        {
            /* The lines it finds as they were are taken wherever it resumed. */
            work = (litryn_stage_work){0};
            const size_t end = offset_of(t.s, "Final");
            CHECK(session_edit(&t, end, end, "Y"));
            CHECK(work.stage[LITRYN_STAGE_COMPOSER].copied != 0);
        }
        session_close(&t);
    }
    puts("PASS a letter that moves a paragraph's paths or line counts apart converges by cost to "
         "go, past a drop cap's lines too, or searches on, as cold; alike, by one offset; one past "
         "a convergence by cost to go resumes before it");
    return true;
}

/* A letter after which a paragraph is better set otherwise to its end (a phase shift) leaves
 * another state than the one the last selection crosses from least at the next checkpoints, by
 * its total and its kept cost to go: the search composes that state's kept least completion, one
 * line at a time, and converges there (PARAGRAPH_OPTIMIZATION "Least completions"). In `sentences`
 * sentences, numbered so that no two are equal, the first two of three letters typed in the second
 * converge by cost to go and the third so. Where they are `equal` and do not hyphenate, two of a
 * checkpoint's states come out alike, and the kept search tells which of them stays: the second and
 * third letters converge by cost to go. With the first the paragraph's first pass finds no way to
 * its end, and the next, searched for the first time, is searched whole. Under verify each letter
 * lays the paragraph out as a cold build does, and so does a letter typed near the paragraph's end
 * after them. */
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
        const bool cost = equal ? e != 0 : e < 2;
        const bool completion = !equal && e == 2;
        CHECK(work.converged_by_cost == cost && work.converged_by_completion == completion);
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
         "least completion, as cold, and so among equal sentences, whose paths tie");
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

/* A text of words drawn from a list, a forced line break after every `lines` of them where that is
 * not zero, and where each of them starts in its source, in UTF-16 code units, the last entry its
 * end. */
enum
{
    DRAWN_WORDS = 2700
};

typedef struct drawn_words
{
    const char *const *words;
    size_t choices, lines, count;
    size_t at[DRAWN_WORDS + 1];
    litryn_u32 x;
} drawn_words;

static size_t drawn_from(drawn_words *d, size_t choices)
{
    d->x = (d->x * 1103515245u + 12345u) & 0x7fffffffu;
    return (d->x >> 16) % choices;
}

/* Writes `count` words into the source between `before` and `after`; its length, zero where it is
 * too long. */
static size_t draw_source(drawn_words *d, const char *before, size_t count, const char *after)
{
    size_t n = (size_t)snprintf(source, CAP, "%s", before);
    for (d->count = 0; d->count < count && n < CAP; ++d->count)
    {
        d->at[d->count] = utf16_units((const unsigned char *)source, n);
        const bool ends = d->lines && (d->count + 1) % d->lines == 0;
        n += (size_t)snprintf(source + n, CAP - n, "%s%s", d->words[drawn_from(d, d->choices)],
                              ends ? "\\newline()" : " ");
    }
    d->at[d->count] = n < CAP ? utf16_units((const unsigned char *)source, n) : 0;
    n += n < CAP ? (size_t)snprintf(source + n, CAP - n, "%s", after) : 0;
    return n < CAP ? n : 0;
}

/* Puts a word, a letter or a paragraph break before one of the words, or takes that word out,
 * `edits` times in three sessions, each laid out as cold. Where `near` is not zero, one word in
 * two is among the first `near`, and a forced line break is put in as well. */
static bool edit_drawn_words(drawn_words *d, session *t, size_t edits, size_t near)
{
    for (size_t e = 0; e < edits && d->count + 1 < DRAWN_WORDS; ++e)
    {
        const size_t word = near && e % 2 ? drawn_from(d, near) : 1 + drawn_from(d, d->count - 1);
        const char *const put = d->words[drawn_from(d, d->choices)];
        const size_t what = near ? drawn_from(d, 5) : e % 4;
        char text[32] = "";
        size_t cut = 0;
        if (what == 0)
        {
            snprintf(text, sizeof(text), "%s ", put);
        }
        else if (what == 1)
        {
            snprintf(text, sizeof(text), "f");
        }
        else if (what == 2)
        {
            cut = d->at[word + 1] - d->at[word];
        }
        else
        {
            snprintf(text, sizeof(text), "%s", what == 3 ? "\n\n" : "\\newline()");
        }
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(session_edit(&t[i], d->at[word], d->at[word] + cut, text));
        }
        const size_t put_length = utf16_units((const unsigned char *)text, strlen(text));
        if (cut)
        {
            --d->count;
            memmove(&d->at[word], &d->at[word + 1], (d->count + 1 - word) * sizeof(*d->at));
        }
        for (size_t i = cut ? word : word + 1; i <= d->count; ++i)
        {
            d->at[i] = d->at[i] + put_length - cut;
        }
    }
    return true;
}

/* A long paragraph set with protrusion whose font joins letters, with words of Hebrew and numbers
 * among its English: every line's edges hang by what stands there, a joined cluster or the end of
 * a word against the paragraph's direction, and with a range of letter spacing its letters are
 * joined within each direction (PARAGRAPH_OPTIMIZATION "A line from its two ends").
 * Letters, words, spaces and paragraph breaks put in and taken out at random places set its lines
 * as cold, the paragraph from left to right and from right to left. To know what a line holds, all
 * the searches of a session compose fewer lines than the text has words: those within one word. */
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
                                        "\342\200\234final\342\200\235",
                                        "typesetting."};
    static const char *const directions[] = {"ltr", "rtl"};
    static const char *const letters[] = {"()", "(min: -1%, max: 1%)"};

    enum
    {
        COUNT = 160
    };

    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    for (litryn_u32 k = 0; k < 4; ++k)
    {
        char before[512];
        snprintf(before, sizeof(before),
                 "\\style(basic, font-family: [\"EB Garamond\", \"Tinos\"], language: \"en-us\", "
                 "direction: %s, align: justify, hyphenate: true, protrusion: true, "
                 "glyph-scaling: (min: 99%%, max: 101%%), letter-spacing: %s)\n"
                 "\\document(style: basic)\n\\paginate(s, margin: 1in){",
                 directions[k % 2], letters[k / 2]);
        drawn_words d = {.words = words, .choices = sizeof(words) / sizeof(*words), .x = k + 1};
        const size_t n = draw_source(&d, before, COUNT, "Final.}\n");
        session t[3];
        CHECK(n && open_three(t, source, n, false) && edit_drawn_words(&d, t, 10, 0));
        for (size_t i = 0; i < 3; ++i)
        {
            if (t[i].work.exact_lines >= COUNT)
            {
                fprintf(stderr,
                        "%s, letter spacing %s, session %zu: %zu lines composed to know them\n",
                        directions[k % 2], letters[k / 2], i, t[i].work.exact_lines);
            }
            CHECK(t[i].work.exact_lines < COUNT);
        }
        CHECK(close_three(t));
    }
    session_families_close(faces);
    puts("PASS joined letters and words against their paragraph's direction hang at its lines' "
         "edges as cold after random edits");
    return true;
}

/* A line that no word lets end where a dash stands alone starts at a dead end, and such starts are
 * looked at after the others (PARAGRAPH_OPTIMIZATION "Dead starts"): of the starts that retire at
 * one break, a search kept for the next edit names the last in the text, whichever was looked at
 * last. A search from the paragraph's start and one resumed say the same. */
static bool dead_starts_retire_alike_when_resumed(void)
{
    static const char *const words[] = {"a",
                                        "of",
                                        "the",
                                        "and",
                                        "\342\200\223",
                                        "na\303\257ve",
                                        "caf\303\251",
                                        "stone",
                                        "tide",
                                        "water",
                                        "river",
                                        "between",
                                        "typesetting",
                                        "interpretation",
                                        "responsibility",
                                        "paragraph"};

    static const struct
    {
        litryn_u32 seed;
        size_t edits;
    } rounds[] = {{305, 12}, {209, 20}};

    for (size_t r = 0; r < sizeof(rounds) / sizeof(*rounds); ++r)
    {
        drawn_words d = {
            .words = words, .choices = sizeof(words) / sizeof(*words), .x = rounds[r].seed};
        const size_t n = draw_source(
            &d,
            "\\style(basic, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", align: "
            "justify, hyphenate: true)\n\\document(style: basic)\n\\paginate(s, margin: 0.9in){",
            330, "Final.}\n");
        session t[3];
        CHECK(n && open_three(t, source, n, false) && edit_drawn_words(&d, t, rounds[r].edits, 0) &&
              close_three(t));
    }
    puts("PASS starts at dead ends retire in a resumed search as in a whole one");
    return true;
}

/* Repeated sentences give a paragraph many ways to break that are as good or nearly so, and an edit
 * in the middle can make another of them the best up to it. The search takes that way's lines as
 * the kept search knew them (PARAGRAPH_OPTIMIZATION "Ways"): a letter, a paragraph break, its
 * removal and some words typed at one place measure no more than half as many lines again in a
 * paragraph three times as long. Each lays it out as cold. */
static bool another_way_to_an_edit_is_kept(void)
{
    static const size_t counts[] = {120, 360};

    static const struct
    {
        const char *text;
        size_t removed;
    } edits[] = {{"x", 0}, {"\n\n", 0}, {"", 2}, {"Northern winds blow. ", 0}};

    size_t made[2] = {0};
    for (size_t c = 0; c < 2; ++c)
    {
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", "
            "align: justify, hyphenate: true, protrusion: true, "
            "glyph-scaling: (min: 99%%, max: 101%%))\n\\document(style: basic)\n"
            "\\paginate(s, margin: (top: 0.75in, right: 1in, bottom: 0.75in, left: 1in)){\n");
        for (size_t i = 0; i < counts[c] && n < CAP; ++i)
        {
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Sentence %zu. The first office begins with fine words and "
                                  "spaces. A paragraph can find its lines together so that a brief "
                                  "word on one line leaves sufficient room for the final sentence. "
                                  "The efficient engine flows every glyph from the official font. ",
                                  i);
        }
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "\n}\n");
        CHECK(n < CAP);
        session t;
        CHECK(open_sessions(&t, 1, source, n, false));
        char middle[32];
        snprintf(middle, sizeof(middle), "Sentence %zu.", counts[c] / 2);
        const size_t at = offset_of(t.s, middle);
        CHECK(at != SIZE_MAX);
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            t.work = (litryn_stage_work){0};
            CHECK(session_edit(&t, at, at + edits[e].removed, edits[e].text));
            made[c] += t.work.stage[LITRYN_STAGE_COMPOSER].made;
        }
        CHECK(close_sessions(&t, 1));
    }
    if (2 * made[1] > 3 * made[0])
    {
        fprintf(stderr, "%zu lines measured, and %zu in three times the text\n", made[0], made[1]);
    }
    CHECK(2 * made[1] <= 3 * made[0]);
    puts("PASS an edit that makes another way to it the best searches no more of a long paragraph "
         "than of a short one, as cold");
    return true;
}

/* A drop cap, a first-line style, lanes and a span give a paragraph's first lines, or all of them,
 * measures of their own or a given end (PARAGRAPH_OPTIMIZATION "First lines"). Its search is kept
 * and resumed as any other's: the same letters measure no more than half as many lines again where
 * the text after them is three times as long. No line they choose is composed again to be placed:
 * the kept ones stand with their plan's values, the others with those of the search and the heights
 * of their certificates (PARAGRAPH_OPTIMIZATION "Kept lines"). They shape some characters round
 * them each, and a letter
 * among the first lines shapes no more than half as many again in the longer text (TYPESETTING
 * "First lines"). Letters, words, paragraph breaks and forced line breaks put in and taken out at
 * random places, one in two among the first lines, lay it out as cold. */
static bool paragraphs_with_first_lines_resume(void)
{
    static const char *const words[] = {"a",       "afternoon",      "boats", "early",      "gulls",
                                        "harbour", "interpretation", "light", "nets",       "of",
                                        "quiet",   "responsibility", "the",   "typesetting"};
    static const char *const mixed[] = {"a",
                                        "after\xc2\xadnoon",
                                        "\342\200\234boats\342\200\235",
                                        "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d",
                                        "gulls,",
                                        "harbour",
                                        "interpretation",
                                        "light-house",
                                        "1984",
                                        "of",
                                        "quiet",
                                        "responsibility",
                                        "the",
                                        "typesetting."};

    static const struct
    {
        const char *page, *block;
    } dresses[] = {{"", ""},
                   {"", "drop-cap: 3"},
                   {"", "first-line-style: opening"},
                   {", columns: 2", "first-line-style: large"},
                   {"", "drop-cap: 2, first-line-style: opening"},
                   {"", "split: 2"},
                   {", columns: 2", "span: all"}};

    static const size_t counts[] = {900, 2700, 240};

    enum
    {
        DRESSES = sizeof(dresses) / sizeof(*dresses),
        LETTERS = 16,
        ROUND = 128 /* The characters shaped again for one letter, at most. */
    };

    for (size_t k = 0; k < DRESSES; ++k)
    {
        size_t made[2] = {0};
        size_t opened[2] = {0};
        for (size_t c = 0; c < 3; ++c)
        {
            char before[512];
            snprintf(before, sizeof(before),
                     "\\style(basic, font-family: \"Tinos\", language: \"en-us\", align: justify, "
                     "hyphenate: true, protrusion: true, glyph-scaling: (min: 99%%, max: 101%%))\n"
                     "\\style(opening, italic: true)\n\\style(large, font-size: 14pt)\n"
                     "\\document(style: basic)\n"
                     "\\paginate(s, margin: 1in%s){\n\\block(%s){",
                     dresses[k].page, dresses[k].block);
            drawn_words d = {.words = c == 2 ? mixed : words,
                             .choices = c == 2 ? sizeof(mixed) / sizeof(*mixed)
                                               : sizeof(words) / sizeof(*words),
                             .x = (litryn_u32)k + 1};
            const size_t n = draw_source(&d, before, counts[c], "Final.}\n}\n");
            session t[3];
            if (c == 2)
            {
                CHECK(n && open_three(t, source, n, false) && edit_drawn_words(&d, t, 12, 24) &&
                      close_three(t));
                continue;
            }
            CHECK(n && open_sessions(t, 1, source, n, false));
            size_t heights = 0;
            size_t shaped = 0;
            for (size_t e = 0; e < LETTERS; ++e)
            {
                t[0].work = (litryn_stage_work){0};
                const size_t at = d.at[200 + 20 * e] + e;
                CHECK(session_edit(&t[0], at, at, "x"));
                made[c] += t[0].work.stage[LITRYN_STAGE_COMPOSER].made;
                heights += t[0].work.height_lines;
                shaped += t[0].work.shaper_bytes;
            }
            if (shaped > (size_t)LETTERS * ROUND)
            {
                fprintf(stderr, "%s%s: %d letters shape %zu characters\n", dresses[k].block,
                        dresses[k].page, (int)LETTERS, shaped);
            }
            CHECK(shaped <= (size_t)LETTERS * ROUND);
            if (heights)
            {
                fprintf(stderr, "%s%s: %d letters compose %zu lines for their heights\n",
                        dresses[k].block, dresses[k].page, (int)LETTERS, heights);
            }
            CHECK(!heights);
            for (size_t e = 0; e < LETTERS; ++e)
            {
                t[0].work = (litryn_stage_work){0};
                const size_t at = d.at[1 + 2 * e] + e;
                CHECK(session_edit(&t[0], at, at, "x"));
                opened[c] += t[0].work.shaper_bytes;
            }
            CHECK(close_sessions(t, 1));
        }
        if (2 * made[1] > 3 * made[0] || 2 * opened[1] > 3 * opened[0])
        {
            fprintf(stderr,
                    "%s%s: %zu lines measured and %zu characters of the first lines shaped, and "
                    "%zu and %zu in three times the text\n",
                    dresses[k].block, dresses[k].page, made[0], opened[0], made[1], opened[1]);
        }
        CHECK(2 * made[1] <= 3 * made[0] && 2 * opened[1] <= 3 * opened[0]);
    }
    puts("PASS a paragraph with a drop cap, a styled first line, lanes or a span is shaped again "
         "round an edit, resumes its search and sets its lines as cold after random edits");
    return true;
}

/* A forced line break ends a part of its paragraph, which is searched by itself, and the parts an
 * edit leaves as they were keep the lines they had (PARAGRAPH_OPTIMIZATION "Parts"). Parts of one
 * line, as in a listing, of a few, as in a verse, and of more than a kept search has between two
 * checkpoints: a letter, a forced break and its removal at one place measure as many lines where
 * the paragraph has three times the parts. Letters, words, paragraph breaks and forced breaks put
 * in and taken out at random places lay it out as cold. */
static bool parts_between_forced_breaks_keep_their_lines(void)
{
    static const char *const words[] = {"a",       "afternoon",      "boats", "early",      "gulls",
                                        "harbour", "interpretation", "light", "nets",       "of",
                                        "quiet",   "responsibility", "the",   "typesetting"};
    static const char *const before =
        "\\style(basic, font-family: \"Tinos\", language: \"en-us\", align: justify, "
        "hyphenate: true, protrusion: true, glyph-scaling: (min: 99%, max: 101%))\n"
        "\\document(style: basic)\n\\paginate(s, margin: 1in){\n";
    static const size_t parts[] = {6, 40, 400};

    static const struct
    {
        const char *text;
        size_t removed;
    } edits[] = {{"x", 0}, {"\\newline()", 0}, {"", 10}, {"\n\n", 0}, {"", 2}};

    for (size_t k = 0; k < sizeof(parts) / sizeof(*parts); ++k)
    {
        size_t made[2] = {0};
        drawn_words d = {.words = words,
                         .choices = sizeof(words) / sizeof(*words),
                         .lines = parts[k],
                         .x = (litryn_u32)k + 1};
        session t[3];
        for (size_t c = 0; c < 2; ++c)
        {
            const size_t n = draw_source(&d, before, c ? 2400 : 800, "Final.\n}\n");
            CHECK(n && open_sessions(t, 1, source, n, false));
            for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
            {
                t[0].work = (litryn_stage_work){0};
                CHECK(session_edit(&t[0], d.at[420], d.at[420] + edits[e].removed, edits[e].text));
                made[c] += t[0].work.stage[LITRYN_STAGE_COMPOSER].made;
            }
            CHECK(close_sessions(t, 1));
            d.x = (litryn_u32)k + 1; /* The longer text starts as the shorter one. */
        }
        if (made[0] != made[1])
        {
            fprintf(stderr, "parts of %zu words: %zu lines measured, and %zu with more parts\n",
                    parts[k], made[0], made[1]);
        }
        CHECK(made[0] == made[1]);
        const size_t n = draw_source(&d, before, k == 2 ? 1000 : 300, "Final.\n}\n");
        CHECK(n && open_three(t, source, n, false) && edit_drawn_words(&d, t, 24, 60) &&
              close_three(t));
    }
    puts("PASS the parts between a paragraph's forced breaks that an edit leaves as they were keep "
         "their lines, as cold after random edits");
    return true;
}

#endif
