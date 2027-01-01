#ifndef LITRYN_REPEATED_TEXT_CHECKS_H
#define LITRYN_REPEATED_TEXT_CHECKS_H
/* Included by test_publication_locality.c after its stopping sessions. A text an artwork repeats is
 * composed once for each set of answers its pages give it, and only for the pages asked for
 * (PUBLISHING "Copies of repeated texts"). */

enum
{
    REPEATED_PAGES = 24,
    REPEATED_CHAPTER = 6
};

/* `pages` pages under a header, a heading at the start of each sixth where they are headed. */
static size_t repeated_text(char *out, size_t cap, const char *header, size_t pages, bool headed)
{
    size_t n = (size_t)snprintf(out, cap,
                                "\\document(font-family: \"Tinos\", font-size: 12pt, size: a5, "
                                "header: {%s})\n\\style(for: \\heading, numbering: \"{n}\")\n"
                                "\\paginate(book){Its first words.\n\n",
                                header);
    for (size_t p = 0; p < pages && n < cap; ++p)
    {
        const char *turned = p ? "\\block(break-before: page){" : "\\block{";
        n += headed && !(p % REPEATED_CHAPTER)
                 ? (size_t)snprintf(out + n, cap - n, "%s\\heading(level: 1){Chapter %c}}\n\n",
                                    turned, (char)('A' + p / REPEATED_CHAPTER))
                 : (size_t)snprintf(out + n, cap - n, "%sWords of page %zu.}\n\n", turned, p);
    }
    n += (size_t)snprintf(out + n, cap - n, "The end.}\n");
    return n < cap ? n : 0;
}

/* How many copies each of an edit's sessions composed beside the `texts` it did. */
static bool copies_composed(const session *t, size_t count, const char *header, const char *name,
                            size_t texts, size_t copies)
{
    bool as_said = true;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t made = t[i].report.stories_evaluated;
        if (made != texts + copies)
        {
            fprintf(stderr, "%s, %s: %zu copies composed, not %zu, in session %zu\n", header, name,
                    made - texts, copies, i);
            as_said = false;
        }
    }
    return as_said;
}

/* What a header asks of its page tells how many of its copies are composed: when the text is
 * opened, a page comes before them all or goes from their middle, a heading's title changes, and
 * the header itself is edited. */
static bool copies_by_what_they_ask(void)
{
    static const struct
    {
        const char *header;
        bool headed;
        size_t opened, added, gone, titled, edited;
    } headers[] = {
        /* Nothing: one for all pages. */
        {"Draft", false, 1, 0, 0, 0, 1},
        /* Its label: one a page, whichever page has it. */
        {"Page \\page-number", false, REPEATED_PAGES, 1, 0, 0, REPEATED_PAGES},
        /* The last page's label: another whenever a page comes or goes. */
        {"Page \\page-number of \\page-count", false, REPEATED_PAGES, REPEATED_PAGES + 1,
         REPEATED_PAGES, 0, REPEATED_PAGES},
        /* The heading before it: none on the first page, then each chapter's. */
        {"\\ref(\\heading(level: 1), show: title)", true, 5, 0, 0, 1, 5},
    };

    bool as_said = true;
    for (size_t i = 0; i < sizeof(headers) / sizeof(*headers); ++i)
    {
        const char *header = headers[i].header;
        const bool headed = headers[i].headed;
        const size_t n = repeated_text(source, CAP, header, REPEATED_PAGES, headed);
        CHECK(n);
        session t[3];
        CHECK(open_three(t, source, n, true));
        as_said = copies_composed(t, 2, header, "opened", 1, headers[i].opened) && as_said;
        CHECK(edit_all(t, 3, "Its first words.",
                       "Its first words.\n\n\\block(break-before: page){And more.}",
                       "a page before all but one"));
        as_said = copies_composed(t, 2, header, "a page added", 1, headers[i].added) && as_said;
        CHECK(edit_all(t, 3, "\\block(break-before: page){Words of page 9.}\n\n", "",
                       "a page of the middle gone"));
        as_said = copies_composed(t, 2, header, "a page gone", 1, headers[i].gone) && as_said;
        if (headed)
        {
            CHECK(edit_all(t, 3, "Chapter B", "Chapter Two", "a heading's title"));
            as_said =
                copies_composed(t, 2, header, "a title changed", 1, headers[i].titled) && as_said;
        }
        /* The text stands: what its headings say is as it was. */
        CHECK(edit_all(t, 3, "header: {", "header: {A ", "a word in the header"));
        as_said = copies_composed(t, 2, header, "itself edited", 0, headers[i].edited) && as_said;
        CHECK(close_three(t));
    }
    CHECK(as_said);
    puts("PASS a repeated text is composed once for each set of answers its pages give it");
    return true;
}

/* A frame's own box in an artwork goes with its text, as Layers hides them: in each copy of a use
 * written in a text, with that copy's. */
static bool copies_have_their_own_boxes(void)
{
    static const char text[] =
        "\\artwork(tag){\\frame(words, x: 0in, y: 0in, width: 0.5in, height: 0.25in, fill: "
        "black){Tag}}\n"
        "\\paginate(body, size: a5){The first \\tag and the second \\tag in a line.}\n";
    session t;
    CHECK(session_open(&t, text, strlen(text), true, 0));
    litryn_vector whole = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snapshot_whole(&snap, &whole));
    static const char name[] = "data-frame-paints=\"";
    const char *at = whole_find(&whole, whole.data, name);
    CHECK(at);
    at += strlen(name);
    size_t paint[2], box[2];
    for (size_t k = 0; k < 2; ++k)
    {
        char *end;
        paint[k] = strtoul(at, &end, 10);
        CHECK(end > at && *end == ':');
        at = end + 1;
        box[k] = strtoul(at, &end, 10);
        CHECK(end > at && *end == (k ? '"' : ' '));
        at = end + 1;
    }
    CHECK(box[0] != box[1] && paint[0] != paint[1]);
    litryn_vector_destroy(&whole);
    session_close(&t);
    puts("PASS a frame's box in each copy of an artwork's text goes with that copy's text");
    return true;
}

/* An artwork's text is painted once for each use of it, those written in a text in the order they
 * are written there: an edit that makes an earlier use again leaves it before the later ones. */
static bool uses_are_painted_as_they_are_written(void)
{
    static const char text[] =
        "\\artwork(tag){\\frame(words, x: 0in, y: 0in, width: 0.5in, height: 0.25in){Tag}}\n"
        "\\paginate(body, size: a5){The first \\tag(height: 0.2in) of them.\n\n"
        "The second \\tag(height: 0.3in) of them.\n\n\\figure(third){\\tag(height: 0.4in)}\n\n"
        "The end.}\n";
    session t[3];
    CHECK(open_three(t, text, strlen(text), true));
    CHECK(edit_all(t, 3, "The first", "The \\emph{first}", "an earlier use made again") &&
          edit_all(t, 3, "The end.", "The \\tag(height: 0.1in) end.", "a use after the others") &&
          edit_all(t, 3, "The second", "\\strong{The} second", "a use between others made again") &&
          edit_all(t, 3, NULL, NULL, "as it was before"));
    CHECK(close_three(t));
    puts("PASS the uses of an artwork in a text are painted as they are written, whichever of them "
         "an edit makes again");
    return true;
}

/* How many of the stopping session's pages are pending. */
static bool pages_pending(const litryn_vector *whole, size_t *pending)
{
    unsigned char states[512];
    const size_t pages = sections_pages(whole);
    CHECK(pages && pages <= sizeof(states) && page_states(whole, pages, states));
    *pending = 0;
    for (size_t p = 0; p < pages; ++p)
    {
        *pending += !(states[p] & 1);
    }
    return true;
}

/* A letter typed in a header composes its copies on the pages in view, at any length, and the
 * first one's, by which it is known what the text asks: the others are pending, painted as they
 * were, until they are asked for. */
static bool a_header_is_composed_where_it_is_seen(void)
{
    enum
    {
        VIEW = 3,
        BATCH = 8
    };

    static const char header[] = "Page \\page-number";
    const size_t n = repeated_text(source, CAP, header, REPEATED_PAGES, false);
    CHECK(n);
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    static const char *const typed[] = {"Page", "Paxge", "Paxyge"};
    size_t pending = 0;
    for (size_t k = 0; k + 1 < sizeof(typed) / sizeof(*typed); ++k)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, VIEW, typed[k], typed[k + 1], whole));
        CHECK(pages_pending(&whole[1], &pending) && pending == REPEATED_PAGES - VIEW);
        CHECK(copies_composed(&t[1], 1, header, "a letter in it, some pages in view", 0, VIEW));
        CHECK(copies_composed(&t[0], 1, header, "a letter in it, every page asked for", 0,
                              REPEATED_PAGES));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    /* A letter in the text meanwhile composes no copy, and leaves those pages pending. */
    litryn_vector whole[2] = {0};
    CHECK(stopping_edit(t, VIEW, "Its first words.", "Its xfirst words.", whole));
    CHECK(pages_pending(&whole[1], &pending) && pending == REPEATED_PAGES - VIEW);
    CHECK(copies_composed(t, 2, header, "a letter in the text", 1, 0));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    /* A batch composes its pages' and no other, and the last batch the rest. */
    size_t matched = 0;
    CHECK(window_prepare(&t[1], VIEW, BATCH, &pending, &matched) &&
          pending == REPEATED_PAGES - BATCH);
    CHECK(copies_composed(&t[1], 1, header, "a batch", 0, BATCH - VIEW));
    CHECK(completed_alike(t, whole));
    CHECK(copies_composed(&t[1], 1, header, "the last batch", 0, REPEATED_PAGES - BATCH));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    t[1].native.demand.built[0].first = BATCH;
    CHECK(stopping_edit(t, BATCH + VIEW, "Paxyge", "Paxyzge", whole));
    t[1].native.demand.built[0].first = 0;
    CHECK(pages_pending(&whole[1], &pending) && pending == REPEATED_PAGES - VIEW - 1);
    CHECK(copies_composed(&t[1], 1, header, "a letter in it, later pages in view", 0, VIEW + 1));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(completed_alike(t, whole));
    CHECK(copies_composed(&t[1], 1, header, "the pages not in view", 0, REPEATED_PAGES - VIEW - 1));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    CHECK(!t[1].memory.live_count && !t[1].memory.metadata_error);
    puts("PASS a letter in a header composes the copies in view, and a completion the rest");
    return true;
}

/* One edit of a session (none without `from`) and its publication exact on `view` pages, zero for
 * all, refused its allocation `site` and then made again: whether there was such an allocation. */
static bool refused_edit(session *t, const char *from, const char *to, size_t view, size_t site,
                         bool *reached)
{
    if (from)
    {
        const size_t at = offset_of(t->s, from);
        CHECK(at != SIZE_MAX);
        const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
        litryn_editor_command command = {.sequence = ++t->sequence,
                                         .revision = t->report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t->s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    some_pages(&t->native.demand, view);
    const size_t started = t->memory.attempts;
    t->memory.fail_on_attempt = started + 1 + site;
    litryn_result r = litryn_editor_session_prepare(t->s, &t->report);
    *reached = t->memory.attempts >= started + 1 + site;
    t->memory.fail_on_attempt = 0;
    CHECK(!t->memory.metadata_error);
    if (*reached && (r != LITRYN_OK || t->report.phase != LITRYN_LIVE_READY))
    {
        r = litryn_editor_session_prepare(t->s, &t->report);
    }
    t->native.demand.some = false;
    CHECK(r == LITRYN_OK && t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK);
    return true;
}

/* Every allocation of an edit of a header, of the rest of its copies and of a page added may fail:
 * nothing leaks, and what the failed publication left is what the next sets out from. */
static bool copies_survive_refused_allocations(void)
{
    enum
    {
        PAGES = 6,
        VIEW = 2
    };

    static const char header[] = "Page \\page-number";
    static const char last[] = "The end.}\n";
    static const char more[] = "The end.}\n\\page(last, size: a5)\n";
    const size_t n = repeated_text(source, CAP, header, PAGES, false);
    CHECK(n);
    session t[1];
    CHECK(open_sessions(t, 1, source, n, true));
    size_t sites[3] = {0};
    for (size_t site = 0, left = 3; left; ++site)
    {
        bool reached[3];
        CHECK(refused_edit(t, "Page \\", "Paxge \\", VIEW, site, &reached[0]) &&
              copies_composed(t, 1, header, "a letter in it", 0, VIEW));
        CHECK(refused_edit(t, NULL, NULL, 0, site, &reached[1]) &&
              copies_composed(t, 1, header, "the rest of its copies", 0, PAGES - VIEW));
        CHECK(refused_edit(t, last, more, 0, site, &reached[2]) &&
              copies_composed(t, 1, header, "a page more", 0, 1));
        CHECK(equals_cold(t[0].s, &t[0].report));
        const size_t added = offset_of(t[0].s, more);
        CHECK(session_edit(t, added + strlen(last), added + strlen(more), ""));
        const size_t typed = offset_of(t[0].s, "xge \\");
        CHECK(session_edit(t, typed, typed + 1, ""));
        left = 0;
        for (size_t k = 0; k < 3; ++k)
        {
            left += reached[k];
            sites[k] += reached[k];
        }
    }
    CHECK(sites[0] > 100 && sites[1] > 100 && sites[2] > 100);
    CHECK(close_sessions(t, 1));
    printf("PASS %zu, %zu and %zu refused allocations of a header's letter, of its other copies "
           "and of a page added leave no leak, and the next publication is as without them\n",
           sites[0], sites[1], sites[2]);
    return true;
}
#endif
