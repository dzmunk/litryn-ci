#ifndef LITRYN_PUBLICATION_REVEAL_CHECKS_H
#define LITRYN_PUBLICATION_REVEAL_CHECKS_H
/* Included by test_publication_locality.c after its sessions and sources: a reveal's stop found
 * through its page (EDITOR_APP "Exact source reveal"). */

/* Every byte of `source` (`n` bytes) revealed through the held text (its page's cells)
 * answers as the control reading every stop does, a whole publication and one with pages left
 * pending alike (a refusal naming the pending page, then, that page asked for, the same answer),
 * and under verify, which reads every stop beside it; *found counts those revealed. */
static bool structural_reveals(size_t n, size_t *found)
{
    session control = {0};
    control.native = session_native;
    control.policy = session_policy();
    control.policy.native = &control.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&control.memory), 8,
                                                  &control.policy, source, n, NULL, 0, NULL,
                                                  &control.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(control.s, &control.report) == LITRYN_OK &&
          control.report.phase == LITRYN_LIVE_READY && control.report.status == LITRYN_OK);
    for (int mode = 0; mode < 3; ++mode)
    {
        const bool pending = mode > 0;
        session t = {0};
        t.native = session_native;
        t.native.reuse_plans = true;
        t.native.update_sections = true;
        t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        t.native.glyph_runs = true;
        t.native.publication_reuse =
            mode == 2 ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t.native.retention_allocator = litryn_allocator_system();
        some_pages(&t.native.demand, pending ? 1 : 0);
        t.policy = session_policy();
        t.policy.native = &t.native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                      source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        for (size_t at = 0; at <= n; ++at)
        {
            const litryn_editor_command want = {
                .revision = control.report.revision, .from = at, .to = at};
            litryn_editor_receipt expected = {0};
            const litryn_result e = litryn_editor_session_reveal(control.s, &want, &expected);
            const litryn_editor_command command = {
                .revision = t.report.revision, .from = at, .to = at};
            litryn_editor_receipt receipt = {0};
            litryn_result r = litryn_editor_session_reveal(t.s, &command, &receipt);
            if (r != LITRYN_OK && receipt.reveal_page)
            {
                CHECK(pending);
                t.native.demand.built[1].first = receipt.reveal_page - 1;
                t.native.demand.built[1].end = receipt.reveal_page;
                CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
                      t.report.status == LITRYN_OK);
                t.native.demand.built[1] = (litryn_page_span){0};
                const litryn_editor_command again = {
                    .revision = t.report.revision, .from = at, .to = at};
                receipt = (litryn_editor_receipt){0};
                r = litryn_editor_session_reveal(t.s, &again, &receipt);
            }
            if ((r == LITRYN_OK) != (e == LITRYN_OK) ||
                (r == LITRYN_OK && (receipt.has_selection != expected.has_selection ||
                                    receipt.selection_from != expected.selection_from ||
                                    receipt.selection_to != expected.selection_to)))
            {
                printf("reveal at %zu (mode %d): %d %d, %zu-%zu against %zu-%zu\n", at, mode,
                       (int)r, (int)e, receipt.selection_from, receipt.selection_to,
                       expected.selection_from, expected.selection_to);
                return false;
            }
            *found += r == LITRYN_OK;
        }
        session_close(&t);
    }
    session_close(&control);
    return true;
}

/* A reveal of a place no written mapping holds (EDITOR_APP "Exact source reveal"): an empty
 * paragraph's, a blank line's, an empty field's, a list item's with no text, a story's first and
 * last empty paragraphs, and blank lines running from one frame through the last into overset
 * text; and of one a line ending holds on an empty line of a listing, or after a \newline that
 * ends its paragraph: each answering as the control does (structural_reveals). */
static bool a_reveal_of_a_structural_place_finds_its_page(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(width: 6in, height: 3in, margin: 0.5in, font-size: "
                                "14pt, hyphenate: false)\n\\paginate(story){\n\n\\blankline\n\n");
    for (size_t p = 1; p <= 12; ++p)
    {
        n += (size_t)snprintf(
            source + n, CAP - n,
            p % 4 == 1   ? "Paragraph %zu has \\emph{} an empty field.\\footnote{A note.}\n\n"
            : p % 4 == 2 ? "Paragraph %zu comes before a blank line.\n\n\\blankline\n\n"
            : p % 4 == 3 ? "\\list{\\item{Item %zu.}\\item{}}\n\n"
            : p % 8 == 0 ? "\\verbatim{\n\nListing %zu\n\nends a page or so.\n\n}\n\n"
                         : "Paragraph %zu ends a page or so.\\newline\n\n",
            p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Omega ends it.\n\n\\blankline\n}\n");
    size_t found = 0;
    CHECK(structural_reveals(n, &found));
    /* No written mappings at all. The requested marker can be many pending pages
     * beyond the first, with every blank paragraph at logical offset zero. */
    n = (size_t)snprintf(source, CAP,
                         "\\document(width: 6in, height: 3in, margin: 0.5in, font-size: "
                         "14pt, hyphenate: false)\n\\paginate(story){");
    for (size_t i = 0; i < 45; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\blankline\n\n");
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(structural_reveals(n, &found));
    /* A story through three frames whose blank lines, after a paragraph on the first page, fill the
     * rest and run on overset, with the text after them. */
    n = (size_t)snprintf(source, CAP,
                         "\\document(font-size: 14pt, hyphenate: false)\n"
                         "\\story(story, through: [f0, f1, f2]){Alpha opens the story.\n");
    for (size_t b = 0; b < 40; ++b)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\n\\blankline\n");
    }
    n += (size_t)snprintf(source + n, CAP - n, "\nOmega is overset.}\n");
    for (size_t f = 0; f < 3; ++f)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "\\page(p%zu, width: 4in, height: 3in){\\frame(f%zu, x: 0.5in, y: "
                              "0.5in, width: 3in, height: 2in)}\n",
                              f, f);
    }
    CHECK(structural_reveals(n, &found));
    CHECK(found > 0);
    printf("PASS a reveal of a structural place finds its stop on its page as the control does "
           "(%zu revealed)\n",
           found);
    return true;
}

/* One session's Find answer for the matches of `ranges` (UTF-16):
 * per match, whether it is counted and its page, target, anchor and focus (-1 for none). */
typedef struct find_answer
{
    bool counted;
    long long page, target, anchor, focus;
} find_answer;

static bool find_in(session *t, const unsigned char *ranges, size_t count, find_answer *out)
{
    litryn_vector facts = {0};
    CHECK(litryn_editor_session_find(t->s, t->report.revision, ranges, count * 16, SIZE_MAX,
                                     &facts) == LITRYN_OK);
    static char text[1 << 20];
    CHECK(facts.length < sizeof(text));
    memcpy(text, facts.data, facts.length);
    text[facts.length] = 0;
    litryn_vector_destroy(&facts);
    for (size_t k = 0; k < count; ++k)
    {
        out[k] = (find_answer){false, -1, -1, -1, -1};
    }
    const char *at = strstr(text, "\"found\":[");
    CHECK(at);
    at += 9;
    while (*at == '[' || *at == ',')
    {
        at += *at == ',';
        size_t k = 0;
        find_answer a = {true, 0, 0, 0, 0};
        int used = 0;
        CHECK(sscanf(at, "[%zu,%lld,%lld,%lld,%lld]%n", &k, &a.page, &a.target, &a.anchor, &a.focus,
                     &used) == 5 &&
              k < count);
        out[k] = a;
        at += used;
    }
    CHECK(*at == ']');
    return true;
}

static void find_range(unsigned char range[16], size_t from, size_t to)
{
    for (size_t i = 0; i < 8; ++i)
    {
        range[i] = (unsigned char)((litryn_u64)from >> (56 - 8 * i));
        range[8 + i] = (unsigned char)((litryn_u64)to >> (56 - 8 * i));
    }
}

/* A page a request asks for in a publication of several stories set in frames is exact (PUBLISHING
 * "Pending pages"), and stays so while another is asked for, whether its text is taken or made
 * again; no other page past the viewport is. */
static bool requested_story_page(litryn_publication_reuse mode)
{
    static const char stories[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
        "\\document(style:basic)\n"
        "\\command(label){ return doc.text(\"Header\") }\n"
        "\\story(a,through:[a-box]){First story's words.}\n"
        "\\story(b,through:[b-box]){Second story's words. \\label}\n"
        "\\story(c,through:[c-box]){Third story's words.}\n"
        "\\story(d,through:[d-box]){Fourth story's words.}\n"
        "\\page(one,width:6in,height:3in){\\frame(a-box,x:0.5in,y:0.5in,width:5in,height:1in)}\n"
        "\\page(two,width:6in,height:3in){\\frame(b-box,x:0.5in,y:0.5in,width:5in,height:1in)}\n"
        "\\page(three,width:6in,height:3in){\\frame(c-box,x:0.5in,y:0.5in,width:5in,height:1in)}\n"
        "\\page(four,width:6in,height:3in){\\frame(d-box,x:0.5in,y:0.5in,width:5in,height:1in)}\n";
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = mode != LITRYN_PUBLICATION_REUSE_OFF;
    t.native.publication_reuse = (int)mode;
    t.native.retention_allocator = litryn_allocator_system();
    t.native.update_sections = true;
    t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t.native.glyph_runs = true;
    some_pages(&t.native.demand, 1);
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  stories, sizeof(stories) - 1, NULL, 0, NULL,
                                                  &t.s) == LITRYN_OK);
    CHECK(session_trust(t.s, ++t.sequence));
    unsigned char states[4];
    const size_t asks[] = {0, 3, 1}; /* None, then the fourth page and the second. */
    for (size_t k = 0; k < 3; ++k)
    {
        const bool exact[4] = {true, k == 2, false, k > 0};
        t.native.demand.built[1].first = asks[k];
        t.native.demand.built[1].end = asks[k] ? asks[k] + 1 : 0;
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        litryn_vector whole = {0};
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole));
        CHECK(sections_pages(&whole) == 4 && page_states(&whole, 4, states));
        litryn_vector_destroy(&whole);
        for (size_t p = 0; p < 4; ++p)
        {
            CHECK((states[p] & 1) == exact[p]);
        }
        /* The second story executed a command. Its display and its source records have
         * different owners. Both its own written text and the following story must remain
         * locatable before their pages are painted. */
        const char *words[] = {"Second", "Fourth"};
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t from = offset_of(t.s, words[i]);
            const size_t to = from + strlen(words[i]);
            CHECK(from < to && to < sizeof(stories));
            const litryn_editor_command at = {
                .revision = t.report.revision, .from = from, .to = to};
            litryn_editor_receipt receipt = {0};
            const litryn_result r = litryn_editor_session_reveal(t.s, &at, &receipt);
            const size_t page = i ? 3 : 1;
            if (!exact[page])
            {
                CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.has_selection &&
                      !receipt.reveal.epoch && receipt.reveal_page == page + 1);
            }
            else
            {
                CHECK(r == LITRYN_OK && receipt.has_selection && !receipt.reveal_page &&
                      receipt.selection_from == from && receipt.selection_to == to);
            }
            unsigned char range[16];
            find_range(range, from, to);
            find_answer match;
            CHECK(find_in(&t, range, 1, &match) && match.counted);
            CHECK(exact[page]
                      ? match.page == -1 && match.anchor >= 0 && match.focus >= 0
                      : match.page == (long long)page && match.anchor == -1 && match.focus == -1);
        }
    }
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    return true;
}

static bool an_asked_page_of_several_stories_is_exact(void)
{
    CHECK(requested_story_page(LITRYN_PUBLICATION_REUSE_ON) &&
          requested_story_page(LITRYN_PUBLICATION_REUSE_VERIFY) &&
          requested_story_page(LITRYN_PUBLICATION_REUSE_OFF));
    puts("PASS a page asked for in a publication of several stories is exact");
    return true;
}

/* Find (EDITOR_APP "Find"): each match of the source text whose ends the text holds is counted,
 * the same whether every page is exact or pages are left pending and the same as the control
 * reading every stop (no held text) counts; its highlight's ends are its ends rounded outward to
 * the nearest stops (a match inside a ligature takes the cluster), the same as the control's once
 * its pending pages are asked for, and under verify as every stop read beside it finds them. A
 * match in a command's name or across a command's start is not counted. */
static bool find_counts_matches_and_rounds_them_outward(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(width: 6in, height: 3in, margin: 0.5in, font-size: "
                                "14pt, hyphenate: false)\n\\paginate(story){\n");
    for (size_t p = 1; p <= 14; ++p)
    {
        n += (size_t)snprintf(
            source + n, CAP - n,
            p % 3 == 1 ? "The office of fine affairs, part %zu.\\footnote{A fluffy "
                         "note.}\n\n"
            : p % 3 == 2
                ? "A \\emph{fine} caf\xc3\xa9 flight of \\strong{ffi} \\{offers\\} %zu.\n\n"
                : "\\blankline\n\nThe final official\\space figure \\verb{a{fi}b} is %zu.\n\n",
            p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Omega ends it.\n}\n");
    static const char *const queries[] = {
        "f",     "i",  "fi",   "ffi",  "ffi}", "fice", "office",   "e f",        "note", "emph",
        "fine}", "ff", "pace", "{fi}", "l\\s", "verb", "\xc3\xa9", "f\xc3\xa9 ", "\\{"};

    enum
    {
        MATCHES = 2048
    };

    static unsigned char ranges[MATCHES * 16];
    static find_answer answers[5][MATCHES];
    size_t counted = 0, total = 0;
    for (size_t qi = 0; qi < sizeof(queries) / sizeof(*queries); ++qi)
    {
        const size_t length = strlen(queries[qi]);
        size_t count = 0;
        for (size_t at = 0; at + length <= n && count < MATCHES;)
        {
            if (memcmp(source + at, queries[qi], length))
            {
                ++at;
                continue;
            }
            /* Its UTF-16 offsets: the bytes before it but each character's trailing bytes. */
            size_t from = at, to = at + length;
            for (size_t b = 0; b < at + length; ++b)
            {
                const bool trailing = ((unsigned char)source[b] & 0xc0) == 0x80;
                from -= trailing && b < at;
                to -= trailing;
            }
            find_range(ranges + count * 16, from, to);
            ++count;
            at += length;
        }
        CHECK(count && count < MATCHES);
        for (int mode = 0; mode < 5; ++mode)
        {
            /* 0 the control, 1 whole, 2 pending, 3 pending under verify, 4 whole under verify. */
            session t = {0};
            t.native = session_native;
            if (mode)
            {
                t.native.reuse_plans = true;
                t.native.update_sections = true;
                t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
                t.native.glyph_runs = true;
                t.native.publication_reuse =
                    mode >= 3 ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
                t.native.retention_allocator = litryn_allocator_system();
                some_pages(&t.native.demand, mode == 2 || mode == 3 ? 1 : 0);
            }
            t.policy = session_policy();
            t.policy.native = &t.native;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8,
                                                          &t.policy, source, n, NULL, 0, NULL,
                                                          &t.s) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
                  t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
            CHECK(find_in(&t, ranges, count, answers[mode]));
            /* Pages left pending: each named page asked for alone, then Find again. */
            for (size_t k = 0; k < count; ++k)
            {
                while (answers[mode][k].page >= 0)
                {
                    const size_t before = answers[mode][k].counted;
                    t.native.demand.built[1].first = (size_t)answers[mode][k].page;
                    t.native.demand.built[1].end = (size_t)answers[mode][k].page + 1;
                    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
                          t.report.status == LITRYN_OK);
                    t.native.demand.built[1] = (litryn_page_span){0};
                    CHECK(find_in(&t, ranges, count, answers[mode]));
                    CHECK(answers[mode][k].counted == before);
                }
            }
            session_close(&t);
            for (size_t k = 0; k < count; ++k)
            {
                const find_answer *a = &answers[mode][k], *c = &answers[0][k];
                if (a->counted != c->counted || a->page != c->page || a->target != c->target ||
                    a->anchor != c->anchor || a->focus != c->focus ||
                    (a->counted && (a->anchor < 0 || a->focus <= a->anchor)))
                {
                    printf("find \"%s\" match %zu (mode %d): %d %lld %lld %lld-%lld against %d "
                           "%lld %lld %lld-%lld\n",
                           queries[qi], k, mode, a->counted, a->page, a->target, a->anchor,
                           a->focus, c->counted, c->page, c->target, c->anchor, c->focus);
                    return false;
                }
            }
        }
        for (size_t k = 0; k < count; ++k)
        {
            counted += answers[1][k].counted;
        }
        total += count;
    }
    CHECK(counted && counted < total);
    printf("PASS Find counts %zu of %zu matches alike whether pages are pending or not and as the "
           "control does, and rounds their ends outward to the same stops\n",
           counted, total);
    return true;
}
#endif
