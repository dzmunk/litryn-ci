#ifndef LITRYN_PAGE_PASS_CHECKS_H
#define LITRYN_PAGE_PASS_CHECKS_H
/* Included by test_publication_locality.c after its sessions and edits: what the compositions of a
 * compile set out from (PUBLISHING "What each composition sets out from"). */

#define PASS_WORDS \
    "the river widens and slows, and the path keeps to the higher ground beside the wall."

/* Chapters of a page each, a reference in each to the page of the one after it, in the last to the
 * first's. */
static size_t page_pass_text(char *out, size_t cap, unsigned chapters)
{
    size_t n = (size_t)snprintf(out, cap,
                                "\\style(for: \\heading, break-before: page)\n"
                                "\\document(width: 3in, height: 4in, margin: 0.25in)\n"
                                "\\paginate(body){\n");
    for (unsigned c = 0; c < chapters && n < cap; ++c)
    {
        n += (size_t)snprintf(out + n, cap - n,
                              "\\heading(h%u){Chapter %u}\n\nBelow weir %u " PASS_WORDS
                              "\n\nBy page \\ref(h%u, show: page) after %u " PASS_WORDS "\n\n",
                              c, c, c, c + 1 < chapters ? c + 1 : 0, c);
    }
    n += (size_t)snprintf(out + n, cap - n, "End.\n}\n");
    return n < cap ? n : 0;
}

/* The stages whose records an edit of a text makes, over all its compositions. */
enum
{
    PASS_STAGES = 5
};

typedef struct page_pass_work
{
    size_t made[PASS_STAGES];
} page_pass_work;

static page_pass_work page_pass_made(const litryn_stage_work *work)
{
    static const litryn_stage stages[PASS_STAGES] = {LITRYN_STAGE_REALIZATION, LITRYN_STAGE_VIEW,
                                                     LITRYN_STAGE_SHAPING, LITRYN_STAGE_LINE_BREAKS,
                                                     LITRYN_STAGE_COMPOSER};
    page_pass_work made;
    for (size_t s = 0; s < PASS_STAGES; ++s)
    {
        made.made[s] = work->stage[stages[s]].made;
    }
    return made;
}

typedef struct page_pass_edit
{
    const char *name, *from, *to;
    bool held;       /* The last composition alone, with the pages the first set. */
    size_t realized; /* The chunks its realizations make; 0 where it moves pages. */
} page_pass_edit;

/* An edit makes its own records alone in each composition, as many at any length: a compile's first
 * and second set out from the last one's first and second. */
static bool page_passes_from_their_own(void)
{
    static const page_pass_edit edits[] = {
        {"a letter", "Below weir 3 the", "Below weir 3 thex", true, 1},
        {"a letter beside a page number", "after 3 the", "after 3 thex", true, 1},
        /* Tried with the pages held, then both: the first makes the last letter's as well. */
        {"a line more", "thex river", "thex river that runs here all year", false, 4},
        {"a line less", "thex river that runs here all year", "the river", false, 3},
        {"a paragraph split", "Below weir 3 the", "Below weir 3\n\nthe", false, 6},
        {"two joined", "Below weir 3\n\nthe", "Below weir 3 the", false, 3},
        {"a page more", "Below weir 3 the", "Below weir 3 \\break(page) the", false, 0},
        {"a page less", "Below weir 3 \\break(page) the", "Below weir 3 the", false, 0},
        {"a letter after them", "Below weir 3 the", "Below weir 3 thex", true, 1},
    };
    static const unsigned chapters[2] = {8, 32};
    static char text[65536];
    page_pass_work made[2][sizeof(edits) / sizeof(*edits)];
    for (size_t k = 0; k < 2; ++k)
    {
        const size_t n = page_pass_text(text, sizeof(text), chapters[k]);
        session t[3];
        CHECK(n && open_three(t, text, n, true));
        litryn_stage_work work;
        t[0].native.work = &work;
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            work = (litryn_stage_work){0};
            CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
            made[k][e] = page_pass_made(&work);
            const litryn_live_report *r = &t[0].report;
            const size_t realized = made[k][e].made[0];
            const bool as_said =
                r->page_passes == 2 && r->first_pages_held == edits[e].held &&
                (!edits[e].realized || (realized == edits[e].realized &&
                                        !memcmp(&made[k][e], &made[0][e], sizeof(**made))));
            if (!as_said)
            {
                fprintf(stderr, "%s in %u chapters: %u passes, held %d, %zu chunks realized\n",
                        edits[e].name, chapters[k], r->page_passes, r->first_pages_held, realized);
            }
            CHECK(as_said);
        }
        CHECK(close_three(t));
    }
    puts(
        "PASS each composition of a compile sets out from the same one of the last: a line more in "
        "a text that shows page numbers makes its own records alone in each, at any length");
    return true;
}

/* A compile of more page passes than the last, and one of fewer (page_references_settle): the third
 * sets out from what the last one shows, and where the second is the last again it is composed once
 * more from there. The edit after it keeps every page but its own. */
static bool page_passes_come_and_go(void)
{
    static const struct
    {
        const char *name, *from, *to;
        unsigned passes;
    } edits[] = {
        {"a pass more", "\\heading(late", SETTLE_PARAGRAPH "\\heading(late", 3},
        {"a pass less", SETTLE_PARAGRAPH "\\heading(late", "\\heading(late", 2},
        {"as many", "Late", "Later", 2},
    };

    static char text[16384];
    const size_t n = settle_text(text, sizeof(text), 60, 60, false);
    session t[3];
    CHECK(n && open_three(t, text, n, true));
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        CHECK(t[0].report.page_passes == edits[e].passes);
    }
    size_t pages[2] = {0};
    CHECK(reuse_tuple(t[0].s, "pageReuse", pages, 2) == 2 && pages[0] == 10 && pages[1] == 9);
    CHECK(close_three(t));
    puts("PASS a compile of more or fewer page passes than the last leaves the next edit its own "
         "page "
         "alone");
    return true;
}

/* An allocation refused in any composition of an edit that moves a line leaves the records of the
 * last kept compile: where the compile fails with it, the edit tried again makes what it makes with
 * none refused; where only an attempt does, at the last page counts or with the pages held, the
 * ordinary route sets out from them. Each is equal to cold, and the next edit makes what it makes
 * after one with none refused. */
static bool page_passes_survive_refusals(void)
{
    static char text[8192];
    static const char typed[] = " that runs here all year";
    static const char before[] = "Below weir 2 the river";
    const size_t n = page_pass_text(text, sizeof(text), 4);
    session t[1];
    CHECK(n && open_sessions(t, 1, text, n, true));
    litryn_stage_work work;
    t[0].native.work = &work;
    const size_t at = offset_of(t[0].s, before) + strlen(before);
    page_pass_work added = {{0}};
    page_pass_work removed = {{0}};
    size_t refused = 0;
    size_t borne = 0;
    const size_t step = test_size_reduced() ? 97 : 23;
    bool reached = true;
    for (size_t turn = 0; reached; ++turn)
    {
        /* First with none refused. */
        CHECK(type_unpublished(&t[0], at, typed));
        const size_t refuse = turn ? (turn - 1) * step + 1 : 0;
        const size_t started = t[0].memory.attempts;
        t[0].memory.fail_on_attempt = refuse ? started + refuse : 0;
        work = (litryn_stage_work){0};
        litryn_result r = litryn_editor_session_prepare(t[0].s, &t[0].report);
        reached = t[0].memory.attempts - started >= refuse;
        t[0].memory.fail_on_attempt = 0;
        const bool failed = r != LITRYN_OK || t[0].report.phase != LITRYN_LIVE_READY ||
                            t[0].report.status != LITRYN_OK;
        CHECK(!failed || (refuse && reached));
        if (failed)
        {
            ++refused;
            work = (litryn_stage_work){0};
            r = litryn_editor_session_prepare(t[0].s, &t[0].report);
            CHECK(r == LITRYN_OK && t[0].report.phase == LITRYN_LIVE_READY &&
                  t[0].report.status == LITRYN_OK);
        }
        borne += refuse && reached && !failed;
        page_pass_work made = page_pass_made(&work);
        const bool as_first = !refuse || failed || !reached;
        CHECK(!turn || !as_first || !memcmp(&made, &added, sizeof(made)));
        added = turn ? added : made;
        CHECK(turn % 16 || equals_cold(t[0].s, &t[0].report));
        work = (litryn_stage_work){0};
        CHECK(session_edit(&t[0], at, at + strlen(typed), ""));
        made = page_pass_made(&work);
        CHECK(!turn || !memcmp(&made, &removed, sizeof(made)));
        removed = turn ? removed : made;
    }
    CHECK(refused && borne && close_sessions(t, 1));
    printf(
        "PASS %zu refused allocations that fail an edit's compile, and %zu that fail an attempt of "
        "it, leave what the next sets out from\n",
        refused, borne);
    return true;
}
#endif
