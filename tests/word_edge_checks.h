#ifndef LITRYN_WORD_EDGE_CHECKS_H
#define LITRYN_WORD_EDGE_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and numbered edits: the word
 * and sentence edges of the cells an edit's capture makes and those it takes. */

enum
{
    EDGED_EDITS = 3
};

/* A letter, a break and a join in one of 121 paragraphs, on pages of a height: how much each reads
 * for edges. */
static bool edited_paragraph_edges(const char *height, size_t read[EDGED_EDITS])
{
    static char text[1 << 16];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\document(width: 3in, height: %s, margin: 0.25in)\n"
                                "\\paginate(p){\n",
                                height);
    for (unsigned i = 0; i < 120 && n < sizeof(text); ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %u has a sentence. And then another, a little longer.\n\n",
                              i);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.\n}\n");
    CHECK(n < sizeof(text));
    session t[2];
    litryn_stage_work work[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.work = &work[i];
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.glyph_runs = true;
        t[i].native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(session_trust(t[i].s, ++t[i].sequence));
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(t[i].report.edge_targets >= 2 * 120); /* From nothing: every one of both. */
    }

    static const struct
    {
        const char *before, *text;
        size_t removed;
    } edits[EDGED_EDITS] = {{"Paragraph 60 has a sen", "x", 0},
                            {"Paragraph 61 has a sentence.", "\n\n", 0},
                            {"Paragraph 61 has a sentence.", "", 2}};

    for (size_t e = 0; e < EDGED_EDITS; ++e)
    {
        work[0] = work[1] = (litryn_stage_work){0};
        CHECK(numbered_edit(t, edits[e].before, edits[e].removed, edits[e].text));
        read[e] = work[0].edge_visits;
        for (size_t i = 0; i < 2; ++i)
        {
            if (!t[i].report.edge_targets || t[i].report.edge_targets > 16)
                fprintf(stderr, "edit %zu, session %zu: %zu targets read\n", e, i,
                        t[i].report.edge_targets);
            CHECK(t[i].report.edge_targets && t[i].report.edge_targets <= 16);
        }
    }
    numbered_close(t);
    return true;
}

/* The word and sentence edges of an edit's capture read the targets its new cells are of and the
 * paragraphs they stand in, not every one of the text, and of the lines beside them those of these
 * paragraphs, however much stands on their page; under verify too, whose capture from nothing
 * reads every one and must equal it; each publication equals a cold one. The worker's capture,
 * whose indexes keep the pages an edit passes. */
static bool edges_read_the_edited_paragraphs(void)
{
    size_t few[EDGED_EDITS], many[EDGED_EDITS];
    CHECK(edited_paragraph_edges("2in", few) && edited_paragraph_edges("8in", many));
    for (size_t e = 0; e < EDGED_EDITS; ++e)
    {
        const bool alone = few[e] && 2 * many[e] < 3 * few[e];
        if (!alone)
            fprintf(stderr, "edit %zu: %zu and %zu read for edges\n", e, few[e], many[e]);
        CHECK(alone);
    }
    puts("PASS an edit's word and sentence edges read its paragraphs alone");
    return true;
}

/* The word and sentence edges of an edit's cells read the cells of the pages shown, their texts and
 * what stands near the ends of the lines the edit leaves, however long the paragraph and however
 * many texts it has: letters, a span and its removal, a paragraph break and its join in the middle
 * of one of 40 sentences read no more in one of 400, of one text, with a word set apart in each
 * sentence, or in a cell, all of whose lines are on the page shown. The sessions show their first
 * page and the edit's. One verifies each publication, and in the end, every page shown, both equal
 * a cold one. */
static bool edges_read_what_is_near_an_edit(void)
{
    static const size_t counts[] = {40, 400};
    /* No two sentences alike: the lines past an edit soon stand as they did. */
    static const char *const drawn[] = {"words", "spaces",          "a word", "interpretation",
                                        "light", "an early office", "quiet",  "responsibility"};

    static const struct
    {
        const char *paper, *before, *word, *after;
    } forms[] = {{"width: 5in, height: 4in", "", "together", ""},
                 {"width: 5in, height: 4in", "", "\\strong{together}", ""},
                 {"width: 20in, height: 100in", "\\table(column-widths: [1fr, 1fr]){\\row{\\cell{",
                  "together", "} | Other.}}"}};

    static const struct
    {
        const char *text;
        size_t removed;
    } edits[] = {
        {"x", 0},    {" y", 0}, {"\\strong{of}", 0}, {"", sizeof("\\strong{of}") - 1}, {"", 3},
        {"\n\n", 0}, {"", 2}};

    enum
    {
        FORMS = sizeof(forms) / sizeof(forms[0]),
        EDITS = sizeof(edits) / sizeof(edits[0])
    };

    size_t read[2 * FORMS] = {0};
    for (size_t j = 0; j < 2 * FORMS; ++j)
    {
        const size_t count = counts[j % 2];
        size_t n = (size_t)snprintf(source, CAP,
                                    "\\style(plain, font-family: \"Tinos\", font-size: 12pt, "
                                    "language: \"en-us\", align: justify, hyphenate: true)\n"
                                    "\\document(style: plain)\n"
                                    "\\paginate(p, %s, margin: 0.5in){\n%s",
                                    forms[j / 2].paper, forms[j / 2].before);
        litryn_u32 x = 1;
        for (size_t i = 0; i < count && n < CAP; ++i)
        {
            x = x * 1103515245u + 12345u;
            n += (size_t)snprintf(source + n, CAP - n,
                                  "Sentence %zu begins with %s and %s. A paragraph chooses "
                                  "its lines %s, so that a short word on one line leaves more room "
                                  "for the next. ",
                                  100 + i, drawn[x >> 16 & 7], drawn[x >> 20 & 7],
                                  forms[j / 2].word);
        }
        n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "Final.%s\n}\n",
                              forms[j / 2].after);
        CHECK(n < CAP);
        char before[32];
        snprintf(before, sizeof(before), "Sentence %zu", 100 + count / 2);
        session t[2];
        litryn_stage_work work[2] = {0};
        for (size_t i = 0; i < 2; ++i)
        {
            t[i] = (session){0};
            t[i].native = session_native;
            t[i].native.reuse_plans = true;
            t[i].native.update_sections = true;
            t[i].native.work = &work[i];
            some_pages(&t[i].native.demand, 1);
            t[i].native.retention_allocator = litryn_allocator_system();
            t[i].native.publication_reuse =
                i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
            t[i].native.glyph_runs = true;
            t[i].native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
            t[i].policy = session_policy();
            t[i].policy.native = &t[i].native;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                          &t[i].policy, source, n, NULL, 0, NULL,
                                                          &t[i].s) == LITRYN_OK);
            CHECK(session_trust(t[i].s, ++t[i].sequence));
            CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
                  t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        }
        for (size_t e = 0; e < EDITS; ++e)
        {
            work[0] = work[1] = (litryn_stage_work){0};
            for (size_t i = 0; i < 2; ++i)
            {
                const size_t at = offset_of(t[i].s, before) + strlen(before);
                CHECK(session_change(&t[i],
                                     &(litryn_editor_source_change){at, at + edits[e].removed,
                                                                    edits[e].text,
                                                                    strlen(edits[e].text)},
                                     1));
            }
            CHECK(work[0].edge_visits);
            read[j] += work[0].edge_visits;
        }
        for (size_t i = 0; i < 2; ++i)
        {
            t[i].native.demand.some = false;
            CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
                  t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
            CHECK(proof_equals_cold(t[i].s, &t[i].report));
        }
        numbered_close(t);
    }
    for (size_t k = 0; k < FORMS; ++k)
    {
        const bool near = 2 * read[2 * k + 1] < 3 * read[2 * k];
        if (!near)
        {
            fprintf(stderr, "%s%s: %zu and %zu read for edges\n", forms[k].before, forms[k].word,
                    read[2 * k], read[2 * k + 1]);
        }
        CHECK(near);
    }
    puts("PASS an edit's word and sentence edges read what is near it, however long its paragraph");
    return true;
}

/* A line an edit leaves as it was takes its word edges again where its text ends at another place:
 * a span set after the line's last word ends the text there, and taking it away joins the text
 * again. Each publication equals a cold one, under verify too. */
static bool word_edges_read_the_text_beside_a_kept_line(void)
{
    static const char text[] =
        "\\style(plain, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", "
        "align: justify, hyphenate: true)\n"
        "\\document(style: plain)\n"
        "\\paginate(p, margin: 0.9in){\n"
        "The responsibility between stone early and typesetting mill afternoon harbour typesetting "
        "office office\n}\n";

    static const struct
    {
        const char *before, *text;
        size_t removed;
    } edits[] = {{"typesetting office", " \\strong{harbour}", 0},
                 {"typesetting office", "", sizeof(" \\strong{harbour}") - 1}};

    session t[2];
    for (size_t i = 0; i < 2; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.retention_allocator = litryn_allocator_system();
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.glyph_runs = true;
        t[i].native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, text, sizeof(text) - 1, NULL, 0,
                                                      NULL, &t[i].s) == LITRYN_OK);
        CHECK(session_trust(t[i].s, ++t[i].sequence));
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
    }
    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t found = offset_of(t[i].s, edits[e].before);
            CHECK(found != SIZE_MAX);
            const size_t at = found + strlen(edits[e].before);
            const litryn_editor_source_change change = {at, at + edits[e].removed, edits[e].text,
                                                        strlen(edits[e].text)};
            CHECK(session_change(&t[i], &change, 1));
            CHECK(equals_cold(t[i].s, &t[i].report));
        }
    }
    numbered_close(t);
    puts("PASS a kept line's word edges follow a span set at its text's end and taken away");
    return true;
}

#endif
