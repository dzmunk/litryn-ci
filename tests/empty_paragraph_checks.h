#ifndef LITRYN_EMPTY_PARAGRAPH_CHECKS_H
#define LITRYN_EMPTY_PARAGRAPH_CHECKS_H
/* Included by test_publication_locality.c after its session helpers. */

/* Consecutive empty paragraphs share a logical offset. Their authored
 * owners and the driver's boundary counts still distinguish every cut. */
static bool marker_edits(size_t count)
{
    static const char more[] = "\n\n\\blankline";
    const size_t width = sizeof(more) - 1;
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(text){\\blankline");
    for (size_t i = 1; i < count; ++i)
    {
        CHECK(n + width + 2 < CAP);
        memcpy(source + n, more, width);
        n += width;
    }
    memcpy(source + n, "}\n", 2);
    litryn_stage_work work = {0};
    const litryn_live_native_policy saved = session_native;
    session_native.retention_allocator = litryn_allocator_system();
    session_native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    session_native.work = &work;
    session_native.update_sections = true;
    session t;
    CHECK(session_open(&t, source, n + 2, true, 0));
    /* The same without the verification, whose reads the targets' count too. */
    litryn_stage_work counted = {0};
    session_native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    session_native.work = &counted;
    session plain;
    CHECK(session_open(&plain, source, n + 2, true, 0));
    session_native = saved;
    /* Advance with the body end, retreat, then edit in the middle. */
    const size_t middle = n - count / 2 * width;
    const size_t positions[] = {n, n + width, n + width, n, middle, middle};
    for (size_t i = 0; i < sizeof(positions) / sizeof(*positions); ++i)
    {
        const size_t at = positions[i];
        const bool remove = i == 2 || i == 3 || i == 5;
        work = (litryn_stage_work){0};
        CHECK(session_edit(&t, at, at + (remove ? width : 0), remove ? "" : more));
        const litryn_stage_count realized = work.stage[LITRYN_STAGE_REALIZATION];
        counted = (litryn_stage_work){0};
        CHECK(session_edit(&plain, at, at + (remove ? width : 0), remove ? "" : more));
        const litryn_stage_count targets = counted.stage[LITRYN_STAGE_TARGETS];
        /* All targets share byte zero. Each paragraph evaluated again costs its
         * row's header and tuple, and the end of the story, which is one of them
         * for an edit there, a row without targets. The cold oracle runs separately. */
        const litryn_stage_count html = work.stage[LITRYN_STAGE_HTML];
        const litryn_stage_count warm = counted.stage[LITRYN_STAGE_HTML];
        CHECK(warm.made == 2 * realized.made - (i < 4) && !warm.compared &&
              warm.copied < LITRYN_BLOCK_CAPACITY);
        const size_t added[] = {1, 2, 1, 0, 1, 0};
        const size_t cold = 2 * (count + added[i]) + 1;
        CHECK(html.made == warm.made + cold && warm.copied == html.copied && !html.compared);
        CHECK(realized.made && realized.made <= 3);
        /* A row of targets for each paragraph that is new, with its blank line's own, and none for
         * the one beside the cut, which stands as it stood. */
        CHECK((targets.made != 0) == (i != 5) && targets.made <= 2 && targets.compared <= 2 &&
              !targets.copied && targets.walked <= 64);
        /* The first four edits are at the end and leave the page count unchanged.
         * Even with empty paragraphs the composer starts at the stated change, and
         * each it sets there takes the plan of an equal one, moved. */
        if (i < 4)
        {
            const litryn_stage_count plans = work.stage[LITRYN_STAGE_COMPOSER];
            CHECK(plans.compared && plans.compared <= 2 && plans.copied <= 6 && plans.walked <= 2);
        }
        /* Its two flat directories still move. */
        CHECK(realized.copied <= count * 2 + 8);
    }
    session_close(&plain);
    /* Growing and shrinking past a page boundary must leave earlier
     * regions alone even when the changed paragraph is in the last one. */
    if (count >= 400)
    {
        char batch[40 * (sizeof(more) - 1) + 1];
        for (size_t i = 0; i < 40; ++i)
        {
            memcpy(batch + i * width, more, width);
        }
        batch[sizeof(batch) - 1] = 0;
        for (size_t i = 0; i < 2; ++i)
        {
            work = (litryn_stage_work){0};
            CHECK(session_edit(&t, n, n + (i ? sizeof(batch) - 1 : 0), i ? "" : batch));
            const litryn_stage_count plans = work.stage[LITRYN_STAGE_COMPOSER];
            CHECK(plans.compared && plans.compared <= 110 && plans.copied <= 128);
        }
    }
    /* Two cuts at the same logical byte. Kept markers between them move by
     * the first splice, those after both by the sum. Undo both in one edit. */
    const size_t left = n - (count * 3 / 4) * width;
    const size_t right = n - (count / 4) * width;
    const litryn_editor_source_change insert[] = {{left, left, more, width},
                                                  {right, right, more, width}};
    const litryn_editor_source_change erase[] = {{left, left + width, "", 0},
                                                 {right + width, right + 2 * width, "", 0}};
    for (size_t i = 0; i < 2; ++i)
    {
        work = (litryn_stage_work){0};
        CHECK(session_change(&t, i ? erase : insert, 2));
        CHECK(edit_realized_in(&t, 1, "two blank paragraph edits"));
        const litryn_stage_count realized = work.stage[LITRYN_STAGE_REALIZATION];
        CHECK(realized.made && realized.made <= 6);
        CHECK(equals_cold(t.s, &t.report));
    }
    size_t length = 0;
    const unsigned char *restored = litryn_editor_session_bytes(t.s, &length);
    CHECK(length == n + 2 && !memcmp(restored, source, length));
    session_close(&t);
    return true;
}

/* Publishing again changes nothing a reader sees: a blank story keeps its initial marker. */
static bool retained_blank_keeps_marker(void)
{
    static const char text[] = "\\paginate(s,margin:0.75in){}\n";
    session t;
    CHECK(session_open(&t, text, sizeof(text) - 1, true, 0));
    WORK(1, 0);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    WORK(0, 1);
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK);
    const size_t found = snapshot_count(&snap, "\"relocation\":[0");
    CHECK(found && found != SIZE_MAX);
    session_close(&t);
    puts("PASS a retained blank story keeps its initial marker");
    return true;
}

#endif
