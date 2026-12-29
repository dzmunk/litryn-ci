#ifndef LITRYN_WORD_EDGE_CHECKS_H
#define LITRYN_WORD_EDGE_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and numbered edits: the word
 * and sentence edges of the cells an edit's capture makes and those it takes. */

/* The word and sentence edges of an edit's capture read the targets of the paragraphs its new cells
 * stand in, not every target of the text: a letter, a break and a join in one of 121 paragraphs
 * read those of the few paragraphs on the edited page alone (each paragraph's targets and the one
 * starting where it ends), under verify too, whose capture from nothing reads every target and
 * must equal it; each publication equals a cold one. The worker's capture, whose indexes keep
 * the pages an edit passes. */
static bool edges_read_the_edited_paragraphs(void)
{
    static char text[1 << 16];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\document(width: 3in, height: 2in, margin: 0.25in)\n"
                                "\\paginate(p){\n");
    for (unsigned i = 0; i < 120 && n < sizeof(text); ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %u has a sentence. And then another, a little longer.\n\n",
                              i);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.\n}\n");
    CHECK(n < sizeof(text));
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
                                                      &t[i].policy, text, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(session_trust(t[i].s, ++t[i].sequence));
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(t[i].report.edge_targets >= 2 * 120); /* From nothing: every target, twice. */
    }

    static const struct
    {
        const char *before, *text;
        size_t removed;
    } edits[] = {{"Paragraph 60 has a sen", "x", 0},
                 {"Paragraph 61 has a sentence.", "\n\n", 0},
                 {"Paragraph 61 has a sentence.", "", 2}};

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        CHECK(numbered_edit(t, edits[e].before, edits[e].removed, edits[e].text));
        for (size_t i = 0; i < 2; ++i)
        {
            if (!t[i].report.edge_targets || t[i].report.edge_targets > 16)
                fprintf(stderr, "edit %zu, session %zu: %zu targets read\n", e, i,
                        t[i].report.edge_targets);
            CHECK(t[i].report.edge_targets && t[i].report.edge_targets <= 16);
        }
    }
    numbered_close(t);
    puts("PASS an edit's word and sentence edges read the targets of its paragraphs alone");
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
