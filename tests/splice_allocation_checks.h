#ifndef SPLICE_ALLOCATION_CHECKS_H
#define SPLICE_ALLOCATION_CHECKS_H

/* Every allocation of an edit's publication failed in turn: included by
 * test_publication_locality.c after its sessions. */

/* A text an edit of one of its paragraphs is swept over, on a paginate's pages. */
typedef struct swept_text
{
    const char *declared; /* Commands before the paginate, and the session trusted; or NULL. */
    const char *opening;  /* What stands before the first paragraph: a blank line there leaves an
                           * empty paragraph's records in the first paragraph's chunk. */
    const char *beside;   /* What stands in every third paragraph, or NULL: a note's body is a chunk
                           * of its own, its mark a span. */
    int paragraphs;
    int edited; /* The one `typed` is typed into. */
    const char *typed;
    bool pages; /* With a contents, exactly the same page matches and retained records too. */
} swept_text;

/* An edit's splices may fail at any allocation (LIVE_PUBLISHING "The paragraph-local fast path"):
 * the publication of `typed` is made with each allocation of it failing in turn. A failed
 * publication leaks nothing and leaves what the next one starts from, which takes the next edit as
 * the last one took it, equal to cold: a letter on the fast path, a paragraph added with the
 * semantic lists made from the last ones. Every `shares`-th allocation from the `share`-th on. */
static bool splice_allocation_failures(const swept_text *of, size_t share, size_t shares)
{
    const int edited = of->edited;
    const char *note = of->beside;
    const char *typed = of->typed;
    const bool check_pages = of->pages;
    static char text[8 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "%s\\paginate(s,margin:0.75in){%s",
                                of->declared ? of->declared : "", of->opening);
    for (int p = 0; p < of->paragraphs; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words so that it wraps again.\n\n",
                              p, note && p % 3 == 1 ? note : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.queries_elsewhere = true;
    t.native.update_sections = true;
    t.native.glyph_runs = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  text, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    trust_sessions = of->declared != NULL;
    CHECK(!trust_sessions || session_trust_now(t.s, ++t.sequence));
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    /* The paragraph's first character, then its second: each a paragraph's edit. */
    char paragraph[32];
    snprintf(paragraph, sizeof(paragraph), "Paragraph %d ", edited);
    const size_t at = offset_of(t.s, paragraph) + 20;
    CHECK(session_edit(&t, at, at, "x"));
    CHECK(session_edit(&t, at + 1, at + 1, "y"));
    /* How the edit and its removal are taken with no failure: the semantic lists made from the
     * last ones, a letter in plain text on the fast path. */
    const bool fast_path = !note && !strchr(typed, '\n');
    const size_t length = strlen(typed);
    CHECK(!fast_path || paragraph_edits_taken(t.s) == 1);
    CHECK(session_edit(&t, at + 2, at + 2, typed));
    const size_t added = paragraph_edits_taken(t.s);
    CHECK(semantics_listed(t.s) == 1 && (!fast_path || added == 1));
    CHECK(session_edit(&t, at + 2, at + 2 + length, ""));
    const size_t removed = paragraph_edits_taken(t.s);
    CHECK(semantics_listed(t.s) == 1 && (!fast_path || removed == 1));
    size_t normal[3] = {0};
    CHECK(!check_pages ||
          (reuse_tuple(t.s, "pageReuse", normal, 3) == 3 && normal[1] && normal[2]));
    size_t tried = 0;
    size_t fast = 0;
    for (size_t site = share - 1;; site += shares, ++tried)
    {
        const litryn_editor_source_change change = {at + 2, at + 2, typed, length};
        litryn_editor_command command = {.sequence = ++t.sequence,
                                         .revision = t.report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        t.memory.fail_on_attempt = t.memory.attempts + 1 + site;
        const size_t started = t.memory.attempts;
        litryn_live_report report;
        const litryn_result r = litryn_editor_session_prepare(t.s, &report);
        const bool reached = t.memory.attempts >= started + 1 + site;
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        if (!reached)
        {
            CHECK(r == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(paragraph_edits_taken(t.s) == added && semantics_listed(t.s) == 1);
            break;
        }
        /* The publication after a failed one is exact. */
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        CHECK(equals_cold(t.s, &t.report));
        /* What was typed taken away is taken as before: what the failed publication left is what
         * the next one starts from. */
        /* Unless its holes compacted the node store, which makes the story whole. */
        const size_t compactions = litryn_editor_session_state(t.s).authored_compactions;
        CHECK(session_edit(&t, at + 2, at + 2 + length, ""));
        /* Equal placement can be rebuilt. Require the same display matches
         * and records as after the removal without an allocation failure. */
        size_t retry[3] = {0};
        CHECK(!check_pages || reuse_tuple(t.s, "pageReuse", retry, 3) == 3);
        fast += (paragraph_edits_taken(t.s) == removed && semantics_listed(t.s) == 1 &&
                 (!check_pages || !memcmp(retry, normal, sizeof(normal)))) ||
                litryn_editor_session_state(t.s).authored_compactions != compactions;
        CHECK(site < 100000);
    }
    CHECK(tried > 100 / shares && fast == tried);
    trust_sessions = false;
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS an edit of paragraph %d%s: %zu allocation failures of its splices leave no leak, "
           "and the next edit is taken as before, equal to cold\n",
           edited,
           of->declared ? " by calls"
           : note       ? " by notes"
                        : "",
           tried);
    return true;
}

/* The splices' allocation sweeps, tests of their own (each attempt opens cold), which ctest runs in
 * `part`s K/M: a text the edit runs a call of again, or those without one. */
static bool splices_survive_refused_allocations(bool called, const char *part)
{
    char *end = NULL;
    const size_t share = strtoul(part, &end, 10);
    const size_t shares = *end == '/' ? strtoul(end + 1, &end, 10) : 0;
    CHECK(!*end && share && share <= shares);
    static const swept_text by_calls = {
        "\\command(said, takes: inline){ return doc.strong{body = doc.forward(body)} }\n",
        "",
        "\\said{ call}",
        6,
        4,
        "z.\n\nOne",
        false};
    if (called)
    {
        return splice_allocation_failures(&by_calls, share, shares);
    }
    const swept_text texts[] = {
        {NULL, "", NULL, 12, 6, "z", false},
        {NULL, "\n\n", NULL, 12, 0, "z", false},
        {NULL, "", "\\footnote{A note on it.}", 12, 4, "z", false},
        {NULL, "", "\\footnote{A note on it.}", 12, 6, "z.\n\nOne", false},
        {NULL, contents_opening(), "", 12, 4, "z", true},
    };
    bool passed = true;
    for (size_t i = 0; passed && i < sizeof(texts) / sizeof(*texts); ++i)
    {
        passed = splice_allocation_failures(&texts[i], share, shares);
    }
    return passed;
}

#endif
