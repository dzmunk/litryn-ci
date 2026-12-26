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

/* With no compile before it a text is composed whole once: its second composition sets out from its
 * first, and makes of it the paragraphs whose page numbers it now knows. */
static bool a_second_composition_sets_out_from_the_first(void)
{
    static const unsigned chapters[2] = {8, 32};
    static char text[65536];
    for (size_t k = 0; k < 2; ++k)
    {
        const size_t n = page_pass_text(text, sizeof(text), chapters[k]);
        litryn_stage_work work = {0};
        session t[1];
        session_native.work = &work;
        const bool opened = n && open_sessions(t, 1, text, n, true);
        session_native.work = NULL;
        CHECK(opened && t[0].report.page_passes == 2);
        const page_pass_work made = page_pass_made(&work);
        /* The first assumes page 1 for each chapter, which is where one stands. Each composition is
         * laid out as often as the other, to find its pages and then on them. */
        const size_t paragraphs = 3 * (size_t)chapters[k] + 1;
        const size_t other = chapters[k] - 1;
        const size_t once = paragraphs + 1 + other;
        const size_t realized = made.made[0];
        const size_t shaped = made.made[2];
        const size_t layouts = realized / once;
        if (realized != layouts * once || shaped != paragraphs + layouts * other)
        {
            fprintf(stderr, "%u chapters: %zu chunks realized, %zu paragraphs shaped\n",
                    chapters[k], realized, shaped);
        }
        CHECK(realized == layouts * once && shaped == paragraphs + layouts * other);
        CHECK(close_sessions(t, 1));
    }
    puts("PASS a text that shows page numbers is composed whole once: its second composition makes "
         "the paragraphs that show another page than the first assumed");
    return true;
}

/* The pages held name each heading, figure and table by what it is (litryn_semantic_page_entry), so
 * they stand when a note begins before some that makes no paragraph, and stand for the next edit as
 * well. Where one is written anew they name nothing that is, and both passes are composed. Contents
 * in a text of their own (`apart`) read of what the edit changed and stand as they were. */
static bool pages_held_name_their_entries(void)
{
    static const struct
    {
        const char *name, *before, *from, *to;
        bool held, apart;
    } edits[] = {
        {"a note with an option no note has, the contents apart", "First words.\n\n", "First words",
         "First \\footnote(nothing: 1){river} words", true, true},
        {"a letter in a heading no contents list",
         "\\heading(contents: false){Weirs}\n\nWords.\n\n", "{Weirs", "{Weirsx", true, true},
        {"a figure written anew, the contents apart",
         "\\figure{\\rectangle(width: 1in, height: 1in)\\caption{The weir}}\n\nFirst words.\n\n",
         "\\figure{", "\\figure(numbering: roman){", false, true},
        {"a note with an option no note has", "First words.\n\n", "First words",
         "First \\footnote(nothing: 1){river} words", true, false},
        {"a note in one left open", "Words\\footnote{A note.\n\nFirst words.\n\n", "First words",
         "First \\footnote{river} words", true, false},
        {"a note in another", "Words\\footnote{First words.}.\n\n", "First words",
         "First\\footnote{river} words", true, false},
        {"a heading written anew", "First words.\n\n", "\\heading{Tides}",
         "\\heading(level: 1){Tides}", false, false},
        {"a figure written anew",
         "\\figure{\\rectangle(width: 1in, height: 1in)\\caption{The weir}}\n\nFirst words.\n\n",
         "\\figure{", "\\figure(numbering: roman){", false, false},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        char text[1024];
        const int n = snprintf(text, sizeof(text),
                               "\\style(for: \\heading, break-before: page)\n"
                               "\\document(width: 4in, height: 3in, margin: 0.25in)\n"
                               "\\paginate(%s){\n\\contents\n\n\\contents(\\figure)\n%s\n%s"
                               "\\heading{Tides}\n\nBelow the weir.\n\n\\heading{Shores}\n\n"
                               "Past the mill.\n}\n",
                               edits[e].apart ? "front" : "body",
                               edits[e].apart ? "}\n\\paginate(body){" : "", edits[e].before);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, (size_t)n, true));
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        for (size_t i = 0; i < 2; ++i)
        {
            const litryn_live_report *r = &t[i].report;
            if (r->page_passes != 2 || r->first_pages_held != edits[e].held)
            {
                fprintf(stderr, "%s: %u passes, held %d\n", edits[e].name, r->page_passes,
                        r->first_pages_held);
            }
            CHECK(r->page_passes == 2 && r->first_pages_held == edits[e].held);
        }
        CHECK(edit_all(t, 3, "Below the", "Below thex", "a letter after it"));
        CHECK(t[0].report.first_pages_held && t[1].report.first_pages_held);
        CHECK(close_three(t));
    }
    puts("PASS the pages held are told of the headings and figures they were set for, whatever "
         "comes before one");
    return true;
}

/* What breaks make of a flow's pages: the one each opens, the blank one before a side it was not
 * on, the one that holds a long note's rest alone, and the pages written in the text among them. An
 * edit that changes any of them composes the text again at what its lines show, never the pages as
 * a sizing pass draws them, and shows what a new session does. Only a page written anew, or no
 * longer, is counted from the start. */
static bool breaks_are_counted_from_the_lines(void)
{
    static const char note[] = " and on past the weir, where the path keeps to the higher ground "
                               "beside the wall and the river below it widens and slows,";
    static char longer[2048];
    size_t n = (size_t)snprintf(longer, sizeof(longer), "Of old");
    for (size_t i = 0; i < 9; ++i)
    {
        n += (size_t)snprintf(longer + n, sizeof(longer) - n, "%s", note);
    }
    CHECK(n < sizeof(longer));

    const struct
    {
        const char *name, *from, *to;
        bool sides, sized; /* Written in a document with sides alone; counted from the start. */
    } edits[] = {
        {"a break", "Below weir 3", "\\break(page)\n\nBelow weir 3", false, false},
        {"a second behind it", "Below weir 6", "\\break(page)\n\nBelow weir 6", false, false},
        {"a letter before both", "Below weir 1", "Below weirs 1", false, false},
        {"a break where one is", "\\break(page)\n\nBelow weir 3",
         "\\break(page)\n\n\\break(page)\n\nBelow weir 3", false, false},
        {"both gone", "\\break(page)\n\n\\break(page)\n\nBelow weir 3", "Below weir 3", false,
         false},
        {"a break to a left page", "Below weir 7", "\\break(left)\n\nBelow weir 7", true, false},
        {"to a right one", "\\break(left)", "\\break(right)", true, false},
        {"to a page of either side", "\\break(right)", "\\break(page)", true, false},
        {"a page more before them", "Below weir 0", "\\break(page)\n\nBelow weir 0", false, false},
        {"a break to a right page", "Below weir 8", "\\break(right)\n\nBelow weir 8", true, false},
        {"a paragraph more before them", "Below weir 0",
         "Another weir " PASS_WORDS "\n\nBelow weir 0", false, false},
        {"a note that runs on past its page", "Of old", longer, false, false},
        {"the note as it was", longer, "Of old", false, false},
        {"a page written in the text", "Below weir 2",
         "\\page(plate){\\rectangle(width: 1in, height: 1in)}\n\nBelow weir 2", false, true},
        {"a break before it", "Below weirs 1", "\\break(page)\n\nBelow weirs 1", false, false},
        {"a break behind it", "Below weir 4", "\\break(page)\n\nBelow weir 4", false, false},
        {"another paragraph before it", "Another weir",
         "Yet another weir " PASS_WORDS "\n\nAnother weir", false, false},
        {"the page gone", "\\page(plate){\\rectangle(width: 1in, height: 1in)}\n\n", "", false,
         true},
    };

    for (size_t sides = 0; sides < 2; ++sides)
    {
        char text[4096];
        size_t at = (size_t)snprintf(text, sizeof(text),
                                     "\\document(width: 3in, height: 2in, margin: 0.25in%s)\n"
                                     "\\paginate(body, header: {Page \\page-number}){\n",
                                     sides ? ", binding: left" : "");
        for (unsigned k = 0; k < 9; ++k)
        {
            at +=
                (size_t)snprintf(text + at, sizeof(text) - at, "Below weir %u " PASS_WORDS "%s\n\n",
                                 k, k == 6 ? "\\footnote{Of old.}" : "");
        }
        at += (size_t)snprintf(text + at, sizeof(text) - at, "End.\n}\n");
        CHECK(at < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, at, true));
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            if (edits[e].sides && !sides)
            {
                continue;
            }
            CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
            for (size_t i = 0; i < 2; ++i)
            {
                const litryn_live_report *r = &t[i].report;
                const bool sized = r->flow_passes != 0;
                if (sized != edits[e].sized || r->flow_speculation_failure != LITRYN_OK)
                {
                    fprintf(stderr, "%s%s: %zu sizing passes, speculation %u, %u stops\n",
                            edits[e].name, sides ? ", with sides" : "", r->flow_passes,
                            r->flow_speculation, r->flow_speculation_stops);
                }
                CHECK(sized == edits[e].sized && r->flow_speculation_failure == LITRYN_OK);
            }
        }
        CHECK(close_three(t));
    }
    puts("PASS the pages breaks open, leave blank or give to a note are counted from the lines");
    return true;
}

static bool pages_shown(const session *t, size_t *pages)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view view;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
    *pages = view.pages;
    return true;
}

/* One edit as a new session shows it, and which way each of the first two sessions composed it. */
static bool edit_held(session t[3], const char *from, const char *to, const char *name, bool held)
{
    CHECK(edit_all(t, 3, from, to, name));
    for (size_t i = 0; i < 2; ++i)
    {
        if (t[i].report.first_pages_held != held)
        {
            fprintf(stderr, "%s: held %d in session %zu\n", name, !held, i);
        }
        CHECK(t[i].report.first_pages_held == held);
    }
    return true;
}

/* A page number an edit brings into a text that showed none of its own is on no page the last
 * first pass set, so both passes are composed, whether it is set beside the edit or pages after it,
 * and where its line moves the text behind it a page on. No other page value is of the text's own
 * place, and the pages held stand for it. */
static bool a_page_number_brought_composes_both_passes(void)
{
    static const struct
    {
        const char *name, *from, *to;
        bool held;
    } edits[] = {
        {"a page number", "First words", "First \\page-number words", false},
        {"one in a note set pages after its mark", "Of old", "Of \\page-number old", false},
        {"a note that holds one", "First words", "First\\endnote{On \\page-number.} words", false},
        {"the page count", "First words", "First \\page-count words", true},
        {"a heading's page", "First words", "First \\ref(tides, show: page) words", true},
        {"plain words", "First words", "First plain words", true},
    };

    static const char head[] = "\\style(for: \\heading, break-before: page)\n"
                               "\\document(width: 3in, height: 2in, margin: 0.25in)\n"
                               "\\paginate(body){\n\\contents\n\n";
    static const char rest[] = "\n\n\\heading(tides){Tides}\n\nBelow the weir\\endnote{Of old.} it "
                               "widens.\n\n\\heading{Notes}\n\n\\endnotes\n\nLast words.\n}\n";
    char text[1024];
    session t[3];
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        const int n = snprintf(text, sizeof(text), "%sFirst words.%s", head, rest);
        CHECK(n > 0 && (size_t)n < sizeof(text) && open_three(t, text, (size_t)n, true));
        CHECK(edit_held(t, edits[e].from, edits[e].to, edits[e].name, edits[e].held) &&
              edit_held(t, "Last words", "Last xwords", "a letter after it", edits[e].held));
        CHECK(edit_all(t, 3, NULL, NULL, "the letter undone") &&
              edit_all(t, 3, NULL, NULL, "it undone") &&
              edit_held(t, "Last words", "Last xwords", "a letter without it", true));
        CHECK(close_three(t));
    }

    /* The number on a line of its own, after each number of lines a page holds: past the last it
     * begins a page, and what the contents list stands a page on. */
    size_t moved = 0;
    for (size_t lines = 0; lines < 8; ++lines)
    {
        char filled[256] = "";
        for (size_t i = 0; i < lines; ++i)
        {
            strcat(filled, "Filled.\\newline ");
        }
        const int n = snprintf(text, sizeof(text), "%s%sBy the mill.%s", head, filled, rest);
        CHECK(n > 0 && (size_t)n < sizeof(text) && open_three(t, text, (size_t)n, true));
        size_t before = 0;
        size_t after = 0;
        CHECK(pages_shown(&t[0], &before));
        CHECK(edit_held(t, "the mill", "the mill\\newline \\page-number", "a line of it", false) &&
              pages_shown(&t[0], &after));
        moved += after == before + 1;
        CHECK(edit_held(t, NULL, NULL, "the line undone", false) && close_three(t));
    }
    CHECK(moved);
    puts("PASS a page number an edit brings into a text composes both passes, wherever it is set");
    return true;
}

/* A compile of more page passes than the last, and one of fewer (page_references_settle): a third
 * composition sets out from what the last one shows, and where the second is the last again it is
 * composed once, from what the second left. The edit after it keeps every page but its own. */
static bool page_passes_come_and_go(void)
{
    static const struct
    {
        const char *name, *from, *to;
        unsigned passes;
        size_t realized; /* The chunks its compositions realize together. */
    } edits[] = {
        {"a pass more", "\\heading(late", SETTLE_PARAGRAPH "\\heading(late", 3, 20},
        {"a pass less", SETTLE_PARAGRAPH "\\heading(late", "\\heading(late", 2, 12},
        {"as many", "Late", "Later", 2, 3},
    };

    static char text[16384];
    const size_t n = settle_text(text, sizeof(text), 60, 60, false);
    session t[3];
    CHECK(n && open_three(t, text, n, true));
    litryn_stage_work work;
    t[0].native.work = &work;
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        work = (litryn_stage_work){0};
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        const size_t realized = page_pass_made(&work).made[0];
        if (t[0].report.page_passes != edits[e].passes || realized != edits[e].realized)
        {
            fprintf(stderr, "%s: %u passes, %zu chunks realized\n", edits[e].name,
                    t[0].report.page_passes, realized);
        }
        CHECK(t[0].report.page_passes == edits[e].passes && realized == edits[e].realized);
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
 * after one with none refused, less its attempt with the pages held where it was these that could
 * not be kept. */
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
    size_t untried = 0;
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
        const bool tried = !turn || made.made[0] == removed.made[0];
        CHECK(!turn || !memcmp(&made, &removed, sizeof(made)) ||
              (!tried && refuse && !failed && made.made[0] + 1 == removed.made[0]));
        untried += !tried;
        removed = turn ? removed : made;
    }
    CHECK(refused && borne && untried <= 1 && close_sessions(t, 1));
    printf(
        "PASS %zu refused allocations that fail an edit's compile, and %zu that fail an attempt of "
        "it, leave what the next sets out from\n",
        refused, borne);
    return true;
}
#endif
