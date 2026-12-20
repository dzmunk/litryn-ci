#ifndef LITRYN_RESUMED_SEARCH_SESSION_CHECKS_H
#define LITRYN_RESUMED_SEARCH_SESSION_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits: a paragraph's
 * resumed search (PARAGRAPH_OPTIMIZATION "Resumed search") as a session's edits make it. */

/* A letter typed near the start of a paragraph set with protrusion moves its paths' totals. By one
 * offset for every state of the frontier at a later checkpoint, the search converges there on the
 * last one; by offsets that differ by state, it converges where the state the last selection
 * crosses from is least by its total and its kept cost to go, and searches on to the paragraph's
 * end where another is, the layout changing as far as that (PARAGRAPH_OPTIMIZATION "Cost to go").
 * Past a convergence by cost to go the kept frontiers' totals but the selection's are another
 * search's, so a letter typed there resumes from no checkpoint past the first letter: taking those
 * totals as its own, it would set another layout than a cold build does. Under verify, each
 * letter lays the paragraph out as a cold build does, its search from the start found with every
 * checkpoint the resumed one kept. */
static bool paths_moved_apart_converge_by_cost_to_go(void)
{
    static const char *const words[] = {
        "a",    "at",    "boats",         "early", "gulls", "harbour", "interpretation",
        "nets", "quiet", "responsibility"};

    /* Each seed's words, and how its first letter's search converges. */
    static const struct
    {
        litryn_u32 seed;
        size_t by_offset, by_cost;
    } cases[] = {{6, 0, 0}, {2, 1, 0}, {8, 0, 1}};

    for (size_t ci = 0; ci < sizeof(cases) / sizeof(*cases); ++ci)
    {
        const litryn_u32 seed = cases[ci].seed;
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify,"
            "hyphenate:true,protrusion:true)\n\\document(style: basic)\n"
            "\\paginate(s,margin:0.75in){");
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
             * "Marker", where no search keeps one. */
            work = (litryn_stage_work){0};
            const size_t end = offset_of(t.s, "Final");
            CHECK(session_edit(&t, end, end, "Y"));
            CHECK(work.stage[LITRYN_STAGE_COMPOSER].copied == 0);
        }
        session_close(&t);
    }
    puts("PASS a letter that moves a paragraph's paths apart converges by cost to go or searches "
         "on, as cold; alike, by one offset; one past a convergence by cost to go resumes before "
         "it");
    return true;
}

#endif
