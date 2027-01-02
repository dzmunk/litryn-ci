/* What one editing session holds as it is edited, by its allocator's live bytes. Included by
 * test_publication_locality.c after its session helpers. */
#ifndef LITRYN_TEST_SESSION_MEMORY_CHECKS_H
#define LITRYN_TEST_SESSION_MEMORY_CHECKS_H

/* Long editing keeps memory: once the edited paragraphs have each been edited, 200 more edits to
 * them raise what the session holds by no more than their share of it. A holder of shaped records
 * that pinned a superseded copy of the whole story would raise it by the story's records. */
static bool long_editing_keeps_memory(void)
{
    enum
    {
        PARAGRAPHS = 48,
        EDITED = 6,
        EDITS = 200
    };

    size_t n = (size_t)snprintf(source, CAP, "\\paginate(long,margin:0.75in){");
    for (size_t p = 0; p < PARAGRAPHS; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %02zu has enough words to wrap across several lines of "
                              "its generated page body, and a few more words besides.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t;
    CHECK(session_open(&t, source, n, true, 0));
    size_t before = 0;
    for (size_t e = 0; e < 2 * EDITED + EDITS; ++e)
    {
        if (e == 2 * EDITED)
        {
            before = test_allocator_live_bytes(&t.memory);
        }
        /* Each edited paragraph takes a letter, then loses it. */
        char name[32];
        snprintf(name, sizeof name, "Paragraph %02zu", e / 2 % EDITED * (PARAGRAPHS / EDITED));
        const size_t at = offset_of(t.s, name) + strlen(name);
        CHECK(e % 2 ? session_edit(&t, at, at + 1, "") : session_edit(&t, at, at, "x"));
    }
    const size_t after = test_allocator_live_bytes(&t.memory);
    const size_t share = before / PARAGRAPHS * EDITED;
    if (after > before + share)
        fprintf(stderr, "long editing: %zu bytes held, then %zu after %d edits (share %zu)\n",
                before, after, EDITS, share);
    CHECK(after <= before + share);
    session_close(&t);
    printf("PASS %d edits to %d of %d paragraphs hold %zu bytes, from %zu\n", EDITS, EDITED,
           PARAGRAPHS, after, before);
    return true;
}

/* A story no longer in the document stays retained with its own words, not with the whole text it
 * was last read from: beside a long comment, which costs only its bytes, stories deleted one by
 * one, each leaving its line, and then a story renamed letter by letter hold no text for each. */
static bool left_stories_hold_their_own_words(void)
{
    enum
    {
        COMMENT = 1 << 20,
        STORIES = 16,
        LETTERS = 16
    };

    size_t n = 0;
    while (n < COMMENT)
    {
        n += (size_t)snprintf(source + n, CAP - n, "-- %060zu\n", n);
    }
    for (size_t k = 0; k < STORIES; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\paginate(s%02zu){Little %02zu.}\n", k, k);
    }
    session t;
    CHECK(session_open(&t, source, n, true, 0));
    for (size_t part = 0; part < 2; ++part)
    {
        size_t before = 0;
        const size_t edits = part ? LETTERS : STORIES - 1;
        for (size_t k = 0; k < edits; ++k)
        {
            char name[64];
            const size_t length = (size_t)snprintf(name, sizeof(name), "\\paginate(s%02zu",
                                                   part ? 0 : STORIES - 1 - k);
            const size_t at = offset_of(t.s, name);
            CHECK(part ? session_edit(&t, at + length, at + length, "x")
                       : session_edit(&t, at, at + length + strlen("){Little 00.}"), ""));
            if (k == 1)
            {
                before = test_allocator_live_bytes(&t.memory);
            }
        }
        const size_t after = test_allocator_live_bytes(&t.memory);
        if (after > before + 2 * n)
            fprintf(stderr, "left stories, %s: %zu bytes held, then %zu; a text is %zu\n",
                    part ? "renamed" : "deleted", before, after, n);
        CHECK(after <= before + 2 * n);
        CHECK(equals_cold(t.s, &t.report));
        printf("PASS %zu stories %s beside a text of %zu bytes hold %zu bytes, from %zu\n", edits,
               part ? "renamed" : "deleted", n, after, before);
    }
    session_close(&t);
    return true;
}

#endif
