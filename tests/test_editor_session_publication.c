/* The publication session: journal, proof, selections, continuation, fitting, repainted pages. */
#include "session_problems.h"
#include "test_editor_session.h"

/* Layout that fails at every text. */
static const char *const every_text[] = {"", NULL};
static const litryn_text_layout_fault always_fails = {LITRYN_TEXT_LAYOUT_SHAPE, every_text};

/* Use actual captured stops, not guessed source offsets, for a selected story. */
static bool story_caret(litryn_editor_session *session, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.framed);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == 0 && !stop.after)
        {
            *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                             .generation = snap.generation,
                                             .revision = snap.revision,
                                             .attempt = snap.attempt,
                                             .publication = snap.publication,
                                             .evaluation = geometry.identity.evaluation,
                                             .resources = geometry.identity.resources,
                                             .target = stop.target,
                                             .anchor = i,
                                             .focus = i};
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* Keys typed one after another, each at the caret the edit before it left, in documents whose
 * text reads page numbers (LANGUAGE §12: a contents with page numbers, a page reference,
 * `\page-number` in text), whose publications settle in more than one pass: the caret survives
 * every settled install, each key lands once, in order, and a key aimed at the publication
 * before is refused. A document reading no page is the control. */
static bool page_number_typing(void)
{
#define PAGED(head, tail) \
    "\\style(new-page, break-before: page)\n\\paginate(body){Alpha beta.\n\n" head \
    "\\heading(one){One}\n\nWords on the first page.\n\n\\heading(two, style: " \
    "new-page){Two}\n\n" tail "}\n"
    static const char *const sources[] = {
        PAGED("", "End."),
        PAGED("\\contents(page-numbers: true)\n\n", "End."),
        PAGED("", "See page \\ref(two, show: page)."),
        PAGED("", "This is page \\page-number."),
        /* The page numbers read in another story than the one typed into. */
        "\\style(new-page, break-before: page)\n\\paginate(body){Alpha beta.\n\n"
        "\\heading(one){One}\n\nWords on the first page.\n\n"
        "\\heading(two, style: new-page){Two}\n\nEnd.}\n"
        "\\paginate(front){\\contents(page-numbers: true)}\n",
        "\\style(new-page, break-before: page)\n\\paginate(body){Alpha beta.\n\n"
        "\\heading(one){One}\n\nWords on the first page.\n\n"
        "\\heading(two, style: new-page){Two}\n\nEnd.}\n"
        "\\paginate(front){See page \\ref(two, show: page).}\n",
    };
#undef PAGED
    /* As a session's default, and as the editor worker runs it: plans, sections and pages reused,
     * stories retained, also across the passes of one settled install. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t k = 0; k < 2 * sizeof(sources) / sizeof(sources[0]); ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (k >= sizeof(sources) / sizeof(sources[0]))
        {
            policy.native = &worker;
        }
        const char *const source = sources[k % (sizeof(sources) / sizeof(sources[0]))];
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1960, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        if (report.status != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
            fprintf(stderr, "page number typing case %zu: status %d phase %d\n", k,
                    (int)report.status, (int)report.phase);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(!(k % (sizeof(sources) / sizeof(sources[0]))) || report.page_passes >= 2);
        /* "Alpha" is logical 0 to 5: the first key before its p, each next at the caret. */
        litryn_live_edit_target caret;
        CHECK(caret_nth(session, 2, 0, &caret));
        static const char keys[] = "XYZ";
        for (size_t i = 0; i < 3; ++i)
        {
            litryn_editor_command c = {.sequence = 1 + i,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = keys + i,
                                       .length = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(!(k % (sizeof(sources) / sizeof(sources[0]))) || report.page_passes >= 2);
            if (!settled_caret(session, &caret))
            {
                fprintf(stderr, "page number typing case %zu, key %zu\n", k, i);
                CHECK(false);
            }
        }
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(length > 22 && !memcmp(bytes + 53, "AlXYZpha", 8));
        CHECK(equals_cold(session, &report));
        /* A key aimed at the publication before the last edit is stale: refused, unapplied. */
        litryn_live_edit_target stale = caret;
        --stale.revision;
        litryn_editor_command old = {.sequence = 4,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .target = stale,
                                     .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                     .text = "W",
                                     .length = 1};
        litryn_editor_receipt receipt;
        (void)litryn_editor_session_execute(session, &old, &receipt);
        CHECK(!receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!memcmp(bytes + 53, "AlXYZpha", 8));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS keys typed at the caret each edit leaves, with a contents with page numbers, a page "
         "reference and a page number in text: each settled install relocates it, every key "
         "lands once, a stale one is refused");
    return true;
}

/* Properties over one header occurrence. Its first two paragraphs share a scope,
 * but a tab changes their alignment. A style for the header overrides both, a block only
 * its own text. */
static bool header_settings(void)
{
    static const char source[] =
        "\\style(for: \\header, align: end)\n"
        "\\document(margin: (top: 2in), header: {Head\n\nPart\\tab Tail\n\n\\block(align: "
        "start){Plain}})\n"
        "\\paginate(body){The first paragraph is long enough to reach each stop.}";
    for (size_t styled = 0; styled < 2; ++styled)
    {
        const char *input = styled ? source : strchr(source, '\n') + 1;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1961, &policy,
                                                      input, strlen(input), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target first, second, third;
        CHECK(caret_nth(session, 1, 0, &first) && caret_nth(session, 6, 0, &second) &&
              caret_nth(session, 17, 0, &third));
        litryn_editor_composition_state state;
        const unsigned alignment = 1u << LITRYN_COMPOSITION_ALIGNMENT;
        CHECK(litryn_editor_session_paragraph_settings(session, first, &state) == LITRYN_OK &&
              state.paragraphs == 1 && !(state.specified & alignment));
        CHECK(!state.spec.justify &&
              state.spec.placement ==
                  (styled ? LITRYN_COMPOSITION_PLACE_END : LITRYN_COMPOSITION_PLACE_CENTER));
        CHECK(litryn_editor_session_paragraph_settings(session, second, &state) == LITRYN_OK &&
              state.paragraphs == 1 && !(state.specified & alignment));
        CHECK(!state.spec.justify &&
              state.spec.placement ==
                  (styled ? LITRYN_COMPOSITION_PLACE_END : LITRYN_COMPOSITION_PLACE_START));
        first.focus = second.focus;
        CHECK(litryn_editor_session_paragraph_settings(session, first, &state) == LITRYN_OK &&
              state.paragraphs == 2 && (state.mixed & alignment) == (styled ? 0u : alignment));
        CHECK(litryn_editor_session_paragraph_settings(session, third, &state) == LITRYN_OK &&
              state.paragraphs == 1);
        CHECK((state.specified & alignment) && !state.spec.justify &&
              state.spec.placement == LITRYN_COMPOSITION_PLACE_START);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    return true;
}

/* A header typed into on the page (EDITING "Headers and footers on the page"): its text on the
 * second page takes a caret and keys, each written in the one `header:` value both pages show, the
 * caret staying on the page typed on; equal to a cold compile, one Undo step each. A footer keyed
 * by page is typed into at the key its page shows. */
static bool header_typing(void)
{
    CHECK(header_settings());

    static const struct
    {
        const char *margin;
        size_t nth; /* Which stop at logical 1 belongs to the second page's copy. */
        const char *typed, *undone;
        size_t until; /* A selection from logical 1 up to this stop, or zero for a caret. */
    } cases[] = {
        {"header: {Head \\page-number}", 2, "header: {HXYead \\page-number}",
         "header: {HXead \\page-number}", 0},
        {"header: {\\block(composer: line){Head}}", 2, "header: {\\block(composer: line){HXYead}}",
         "header: {\\block(composer: line){HXead}}", 0},
        /* Both pages are first ones: the second opened by its heading's page break. */
        {"footer: (first: {Foot}, rest: none)", 2, "footer: (first: {FXYoot}, rest: none)",
         "footer: (first: {FXoot}, rest: none)", 0},
        /* Across the whole page-number field, leaving the neighbouring page count in place. */
        {"footer: {Page \\page-number of \\page-count}", 2, "footer: {PXY \\page-count}",
         "footer: {PX \\page-count}", 9},
        {"header: (first: {Page \\page-number of \\page-count}, rest: {More})", 2,
         "header: (first: {PXY \\page-count}, rest: {More})",
         "header: (first: {PX \\page-count}, rest: {More})", 9},
    };

    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t k = 0; k < 2 * sizeof(cases) / sizeof(cases[0]); ++k)
    {
        char source[256];
        snprintf(source, sizeof(source),
                 "\\style(new-page, break-before: page)\n\\document(%s)\n"
                 "\\paginate(body){Alpha beta.\n\n\\heading(two, style: new-page){Two}\n\nEnd.}\n",
                 cases[k / 2].margin);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        policy.native = k % 2 ? &worker : policy.native;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1961, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(caret_nth(session, 1, cases[k / 2].nth, &caret));
        /* Properties resolves the selected copy's paragraph before and after each edit.
         * In the line-composer case the two headers surround the body in stop order. */
        const bool line = strstr(cases[k / 2].margin, "composer: line") != NULL;
        litryn_editor_composition_state state;
        for (size_t hit = 0; hit < 3; ++hit)
        {
            litryn_live_edit_target t;
            CHECK(caret_nth(session, 1, hit, &t));
            CHECK(litryn_editor_session_paragraph_settings(session, t, &state) == LITRYN_OK);
            CHECK(state.paragraphs == 1 &&
                  state.spec.composer ==
                      (line && hit != 1 ? LITRYN_COMPOSER_LINE : LITRYN_COMPOSER_PARAGRAPH));
        }
        if (cases[k / 2].until)
        {
            litryn_live_edit_target end;
            CHECK(caret_nth(session, cases[k / 2].until, cases[k / 2].nth, &end));
            caret.focus = end.anchor;
        }
        static const char keys[] = "XY";
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_editor_command c = {.sequence = 1 + i,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = keys + i,
                                       .length = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            /* After the key, on the second page's copy: the stop after it or the one before the
             * next letter there (stops are two to a cell). */
            litryn_live_edit_target there;
            CHECK(settled_caret(session, &caret) &&
                  caret_nth(session, 2 + i, cases[k / 2].nth, &there) &&
                  caret.focus == caret.anchor && there.anchor - caret.anchor <= 1);
            CHECK(litryn_editor_session_paragraph_settings(session, c.target, &state) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            CHECK(litryn_editor_session_paragraph_settings(session, caret, &state) == LITRYN_OK &&
                  state.paragraphs == 1 &&
                  state.spec.composer == (line ? LITRYN_COMPOSER_LINE : LITRYN_COMPOSER_PARAGRAPH));
        }
        CHECK(session_holds(session, cases[k / 2].typed));
        CHECK(equals_cold(session, &report));
        litryn_editor_command undo = {.sequence = 3,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(session_holds(session, cases[k / 2].undone));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a header typed into on its second page: one value written, the caret kept on that "
         "page, equal to cold, one Undo step a key; a footer by page at the key its page shows");
    return true;
}

/* Text typed on a page whose header or footer shows none or nothing (EDITING "Headers and footers
 * on the page"): written where the page reads it, the caret after it in that page's copy, one
 * Undo step; a page showing text, a line break and a NUL refuse with the source unchanged. */
static bool margin_typed(void)
{
    static const struct
    {
        const char *document;
        unsigned field;
        const char *text, *typed;
        litryn_result status;
    } cases[] = {
        {"", 0, "Hi", "\\document(header: {Hi})", LITRYN_OK},
        {"\\document(header: {})\n", 0, "H{i", "\\document(header: {H\\{i})", LITRYN_OK},
        /* Both pages are first ones: the second opened by its heading's page break. */
        {"\\document(header: (first: none, rest: {R}))\n", 0, "Hi",
         "\\document(header: (first: {Hi}, rest: {R}))", LITRYN_OK},
        {"\\document(footer: none)\n", 1, "Hi", "\\document(footer: {Hi})", LITRYN_OK},
        {"\\document(header: {Head})\n", 0, "Hi", NULL, LITRYN_ERROR_INVALID_ARGUMENT},
        {"", 0, "H\ni", NULL, LITRYN_ERROR_INVALID_ARGUMENT},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        char source[256];
        snprintf(source, sizeof(source),
                 "\\style(new-page, break-before: page)\n%s"
                 "\\paginate(body){Alpha beta.\n\n\\heading(two, style: new-page){Two}\n\nEnd.}\n",
                 cases[k].document);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1961, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        const litryn_editor_command c = {.sequence = 1,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_MARGIN_TYPED,
                                         .furniture_field = cases[k].field,
                                         .from = 1,
                                         .text = cases[k].text,
                                         .length = strlen(cases[k].text)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == cases[k].status);
        if (cases[k].status != LITRYN_OK)
        {
            CHECK(!receipt.update.committed && session_holds(session, source));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
            continue;
        }
        CHECK(receipt.update.committed && session_holds(session, cases[k].typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        /* After the text, in the second page's copy: the body's stop first, then each page's. */
        litryn_live_edit_target caret, there;
        CHECK(settled_caret(session, &caret) && caret_nth(session, 0, 2, &there) &&
              caret.target == there.target && caret.anchor > there.anchor);
        litryn_editor_command undo = {.sequence = 2,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              session_holds(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS text typed on a page showing no header or footer: written where that page reads "
         "it, the caret after it there, one Undo step; text shown, a line break refused");
    return true;
}

/* The `data-image` attributes of a session's whole sections, one record per painted image. */
static size_t painted_images(litryn_editor_session *session)
{
    litryn_live_snapshot snap;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    size_t count = 0;
    static const char marker[] = "data-image=\"";
    litryn_vector whole;
    if (!snapshot_whole(&snap, &whole))
    {
        return SIZE_MAX;
    }
    for (size_t i = 0; i + sizeof(marker) - 1 <= whole.length; ++i)
    {
        count += !memcmp((const char *)whole.data + i, marker, sizeof(marker) - 1);
    }
    litryn_vector_destroy(&whole);
    return count;
}

/* A page tree object deleted from a page whose text did not change repaints that page, as the
 * editor worker runs it (sections, plans and pages reused): what a page paints besides its text is
 * in its name, each graphic by value. An image (its painted records counted) and a rectangle
 * (equal to cold), each deleted and restored. */
static bool deleted_page_object_repaints(void)
{
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
#if LITRYN_NATIVE_RASTER
    {
        static const char doc[] =
            "\\paginate(article){Text.\n\n\\figure(fig-a){\\group(width: 3in, height: 2in, fit: "
            "contain, alt: \"\"){\\image(\"images/27f45f710ae1d156.png\")}\\caption{Caption}}}\n"
            "\\page(width:6in,height:9in){\n"
            "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:2in)\n}\n";
        static const char placed[] =
            "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:2in)\n";
        litryn_editor_session *session = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 790, &policy, doc,
                                                      strlen(doc), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                                   test_png_bytes,
                                                   sizeof(test_png_bytes)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        const size_t before = painted_images(session);
        CHECK(replace_in(session, placed, "", 2, &report));
        CHECK(painted_images(session) + 1 == before);
        CHECK(replace_in(session, "\\page(width:6in,height:9in){\n",
                         "\\page(width:6in,height:9in){\n  \\image(\"images/27f45f710ae1d156.png\","
                         "x:1in,y:1in,width:2in)\n",
                         3, &report));
        CHECK(painted_images(session) == before);
        litryn_editor_session_destroy(session);
    }
#endif
    static const char shapes[] = "\\paginate(article){Text.}\n"
                                 "\\page(width:6in,height:9in){\n"
                                 "  \\rectangle(x:1in,y:1in,width:2in,height:1in,fill:black)\n"
                                 "  \\rectangle(x:1in,y:3in,width:2in,height:1in,fill:black)\n}\n";
    static const char last[] = "  \\rectangle(x:1in,y:3in,width:2in,height:1in,fill:black)\n";
    test_allocator_state memory = {0};
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 791, &policy,
                                                  shapes, strlen(shapes), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(replace_in(session, last, "", 2, &report));
    CHECK(equals_cold(session, &report));
    CHECK(replace_in(session, "fill:black)\n}",
                     "fill:black)\n"
                     "  \\rectangle(x:1in,y:3in,width:2in,height:1in,fill:black)\n}",
                     3, &report));
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a page tree object deleted from a page with unchanged text repaints it, as the "
         "worker runs it; restored, it paints again");
    return true;
}

/* As the worker runs it (sections, retention on the session's allocator), every allocation of a
 * warm sections publication may fail, among them each repainted page's record and its segment:
 * nothing leaks, and the next prepare equals cold. Each failure
 * follows its own edit, lines added to or taken from the first of three pages, so every site is
 * reached from a warm retention with every page repainted; every 97th retry, and the last, equals
 * cold. */
static bool sections_paint_allocation_failures(void)
{
    char doc[8192] = "\\paginate(article){";
    for (int k = 0; k < 72; ++k)
    {
        char paragraph[160];
        snprintf(paragraph, sizeof(paragraph),
                 "Paragraph %d tells the tide went out farther than anyone could see.%s", k,
                 k < 71 ? "\n\n" : "}\n");
        strcat(doc, paragraph);
    }
    test_allocator_state memory = {0};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = test_allocator_make(&memory);
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 792, &policy, doc,
                                                  strlen(doc), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    /* Lines added to and taken from the first page, so every page after it is repainted. */
    static const char added[] = "Added words that make the paragraph longer by more than two "
                                "whole lines of this page, so that every later line moves down "
                                "and each page after it paints again. ";
    static const char grown[] = "Added words that make the paragraph longer by more than two "
                                "whole lines of this page, so that every later line moves down "
                                "and each page after it paints again. Paragraph 3 ";
    size_t sites = 0;
    for (;; ++sites)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, sites % 2 ? grown : "Paragraph 3 ");
        CHECK(found);
        const size_t at = (size_t)(found - bytes);
        const litryn_editor_source_change change = {at, at, added, strlen(added)};
        const litryn_editor_source_change erase = {at, at + strlen(added), "", 0};
        litryn_editor_command edit = {.sequence = 2 + 2 * sites,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = sites % 2 ? &erase : &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        memory.fail_on_attempt = memory.attempts + 1 + sites;
        const size_t started = memory.attempts;
        const litryn_result r = litryn_editor_session_prepare(session, &report);
        const bool reached = memory.attempts >= started + 1 + sites;
        memory.fail_on_attempt = 0;
        CHECK(!memory.metadata_error);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(sites % 97 || equals_cold(session, &report));
        if (!reached)
        {
            CHECK(r == LITRYN_OK && equals_cold(session, &report));
            break;
        }
        CHECK(sites < 100000);
    }
    CHECK(sites > 100);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    printf("PASS a warm sections publication: %zu allocation failures leave no leak and equal cold "
           "after\n",
           sites);
    return true;
}

/* How many entries of the current sections have no bytes: all are units of the packet. */
static bool unmade_entries(litryn_editor_session *session, size_t *out)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.segment_count);
    *out = 0;
    for (size_t j = 0; j < snap.segment_count; ++j)
    {
        const litryn_section_segment *s = snap.segments[j];
        for (size_t k = 0; k < s->count; ++k)
        {
            const bool without = s->entries[k].length && !litryn_section_entry_bytes(s, k);
            CHECK(!without || s->entries[k].kind == 2);
            *out += without;
        }
    }
    return true;
}

static litryn_result session_read(void *user, const litryn_section_segment *segment, size_t entry,
                                  const unsigned char **bytes)
{
    return litryn_editor_session_entry_bytes(user, segment, entry, bytes);
}

/* The current output whole, as a response writes it. */
static bool output_whole(litryn_editor_session *session, litryn_vector *out)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.segment_count);
    return sections_join(snap.html, snap.segments, snap.segment_count, snap.sections_length,
                         session_read, session, out);
}

/* Reads each entry of the current output, in order, up to the first that cannot be. */
static litryn_result output_read(litryn_editor_session *session)
{
    litryn_live_snapshot snap;
    litryn_result r = litryn_editor_session_snapshot(session, &snap);
    for (size_t j = 0; r == LITRYN_OK && j < snap.segment_count; ++j)
    {
        for (size_t k = 0; r == LITRYN_OK && k < snap.segments[j]->count; ++k)
        {
            const unsigned char *bytes;
            r = session_read(session, snap.segments[j], k, &bytes);
        }
    }
    return r;
}

/* The units of the packet's pages are made where an output is read, from the publication's records
 * (litryn_native_publication_entry_bytes): the sections hold their lengths alone. Through typing,
 * lines moved onto later pages and pages added and removed, every output is that of a session which
 * makes each at once, those taken from the last publication too, and compares them (verify).
 * Reading fails cleanly at each allocation and then succeeds. */
static bool packet_units_are_made_as_read(void)
{
    char doc[16384] = "\\paginate(article){";
    for (int k = 0; k < 90; ++k)
    {
        char paragraph[160];
        snprintf(paragraph, sizeof(paragraph),
                 "Paragraph %d tells the tide went out farther than anyone could see.%s", k,
                 k < 89 ? "\n\n" : "}\n");
        strcat(doc, paragraph);
    }
    test_allocator_state memory = {0};
    litryn_live_native_policy native[2];
    litryn_live_policy policy[2];
    litryn_editor_session *session[2] = {NULL, NULL};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_allocator a = i ? litryn_allocator_system() : test_allocator_make(&memory);
        native[i] = session_native;
        native[i].reuse_plans = native[i].update_sections = native[i].glyph_runs = true;
        native[i].publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        native[i].queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        native[i].retention_allocator = a;
        policy[i] = session_policy();
        policy[i].native = &native[i];
        CHECK(litryn_editor_session_create_with_files(a, 793 + i, &policy[i], doc, strlen(doc),
                                                      NULL, 0, NULL, &session[i]) == LITRYN_OK);
    }
    static const char typed[] = "x";
    static const char lines[] = "Added words that make the paragraph longer by more than two "
                                "whole lines of this page, so that every later line moves down. ";
    char pages[4096] = "";
    for (int k = 0; k < 20; ++k)
    {
        strcat(pages, "Added paragraph that takes a page's share of lines.\n\n");
    }

    const struct
    {
        const char *at, *text;
        bool erase;
    } edits[] = {
        {"Paragraph 40 ", typed, false}, {"Paragraph 41 ", typed, false},
        {"Paragraph 3 ", lines, false},  {"Paragraph 3 ", lines, true},
        {"Paragraph 2 ", pages, false},  {"Paragraph 50 ", typed, false},
        {"Paragraph 2 ", pages, true},   {"Paragraph 60 ", typed, false},
    };

    size_t read = 0;
    for (size_t e = 0; e <= sizeof(edits) / sizeof(edits[0]); ++e)
    {
        litryn_vector whole[2] = {{0}, {0}};
        for (size_t i = 0; i < 2; ++i)
        {
            if (e)
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session[i], &length);
                const char *found =
                    strstr(bytes, edits[e - 1].erase ? edits[e - 1].text : edits[e - 1].at);
                CHECK(found);
                const size_t at = (size_t)(found - bytes);
                const size_t n = strlen(edits[e - 1].text);
                const litryn_editor_source_change change =
                    edits[e - 1].erase
                        ? (litryn_editor_source_change){at, at + n, "", 0}
                        : (litryn_editor_source_change){at, at, edits[e - 1].text, n};
                litryn_editor_command edit = {.sequence = 1 + e,
                                              .revision =
                                                  litryn_editor_session_state(session[i]).revision,
                                              .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                              .changes = &change,
                                              .count = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session[i], &edit, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session[i], &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            size_t unmade;
            CHECK(unmade_entries(session[i], &unmade) && !unmade == (i == 1));
            read += unmade;
            for (size_t fail = 1, refused = 1; !i && e == 3 && refused; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                const litryn_result r = output_read(session[0]);
                refused = memory.attempts >= memory.fail_on_attempt;
                memory.fail_on_attempt = 0;
                CHECK(!memory.metadata_error &&
                      r == (refused ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
            }
            CHECK(output_whole(session[i], &whole[i]));
            litryn_editor_session_release_paint(session[i]);
        }
        CHECK(whole[1].length == whole[0].length &&
              !memcmp(whole[1].data, whole[0].data, whole[0].length));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    litryn_editor_session_destroy(session[0]);
    litryn_editor_session_destroy(session[1]);
    CHECK(!memory.live_count);
    printf("PASS packet units made as they are read: %zu in %zu outputs, equal to verified ones\n",
           read, sizeof(edits) / sizeof(edits[0]) + 1);
    return true;
}

/* The inspection capture stages a page's regions in parts (litryn_inspection_limits.part_regions,
 * here 40, so every page has many and lines cross them): edits that move lines onto other pages
 * pass the moved lines' regions on, a line across two parts of its old page built instead, and
 * every prepare, each reused page verified against a cold capture, equals cold. */
static bool inspection_parts_typing(void)
{
    char doc[8192] = "\\paginate(article){";
    for (int k = 0; k < 40; ++k)
    {
        char paragraph[160];
        snprintf(paragraph, sizeof(paragraph),
                 "Paragraph %d tells the tide went out farther than anyone could see.%s", k,
                 k < 39 ? "\n\n" : "}\n");
        strcat(doc, paragraph);
    }
    litryn_native_capture_limits parts = litryn_native_capture_default_limits();
    parts.inspection.part_regions = 40;
    test_allocator_state memory = {0};
    /* As the worker runs it, its reused pages verified. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = test_allocator_make(&memory);
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    worker.capture_limits = &parts;
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 792, &policy, doc,
                                                  strlen(doc), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    static const char added[] = "Added words that make the paragraph longer by a line or two. ";
    for (size_t k = 0; k < 6; ++k)
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *found = strstr(bytes, k % 2 ? added : "Paragraph 3 ");
        CHECK(found);
        const size_t at = (size_t)(found - bytes);
        const litryn_editor_source_change change = {at, at, added, strlen(added)};
        const litryn_editor_source_change erase = {at, at + strlen(added), "", 0};
        litryn_editor_command edit = {.sequence = 2 + k,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = k % 2 ? &erase : &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
              equals_cold(session, &report));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a page's regions captured in parts: moved lines across parts equal cold");
    return true;
}

/* Paragraphs written before a footnote's in a text that begins on a line of its own, whose first
 * unit of contexts so begins with one that encloses the text: where a paragraph's bytes end a unit
 * and as many contexts, written alike, follow it as that unit held, the footnote's size is still of
 * the enclosing context, by its number and not by its place in the unit. Every prepare's sections
 * are the cold output's. */
static bool contexts_named_from_a_later_unit(void)
{
    static const char doc[] =
        "\\style(basic,font-size:12pt)\n\\document(style:basic)\n\\paginate(t){\nFirst.\n\n"
        "\\ellipse(anchor:top,width:1in,height:1in,fill:black)\nBeside it.\n\nNext.\n\nFurther.\n\n"
        "Last\\footnote{Small.} of the text.\n}\n";
    test_allocator_state memory = {0};
    /* As the worker runs it, what it reuses verified. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = test_allocator_make(&memory);
    litryn_live_policy policy = session_policy();
    policy.native = &worker;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 793, &policy, doc,
                                                  strlen(doc), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    /* A paragraph in 32 ends a unit by its own bytes: written, then taken away again. */
    const size_t at = (size_t)(strstr(doc, "Next") - doc);
    for (unsigned k = 0; k < 128; ++k)
    {
        char added[64];
        const int length =
            snprintf(added, sizeof(added), "Paragraph %u.\n\nOne.\n\nTwo.\n\nThree.\n\n", k / 2);
        CHECK(length > 0 && (size_t)length < sizeof(added));
        const litryn_editor_source_change change = {at, k % 2 ? at + (size_t)length : at, added,
                                                    k % 2 ? 0 : (size_t)length};
        const litryn_editor_command edit = {.sequence = 2 + k,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS contexts of a later unit name what encloses the text as a cold output does");
    return true;
}

static const char publication_document[] =
    "\357\273\277-- keep exact\r\n"
    "\\style(basic,align:justify)\n"
    "\\document(style:basic)\r\n"
    "\\page(page,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(g,x:1in,y:3in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(h,x:1in,y:5in,width:3in,height:2in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\\story(a,through:[f]){Alpha}\r\n"
    "\\story(b,through:[g]){\\block(composer:line){Beta}}\r\n"
    "\\story(c,through:[h]){\\generated}\r\n"
    "\r\n"
    "\r\n"
    "\r\n"
    "\\command(generated){ return doc.text('Read only') }\n"
    "\r\n";

static bool selected_story_journal(void)
{
    const char *source = publication_document;
    const char *alpha = strstr(source, "Alpha");
    CHECK(alpha);
    const size_t at = (size_t)(alpha - source);
    char changed[sizeof(publication_document) + 1];
    memcpy(changed, source, at);
    changed[at] = 'X';
    memcpy(changed + at + 1, source + at, sizeof(publication_document) - at);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1934, &policy,
                                                  source, sizeof(publication_document) - 1, NULL, 0,
                                                  NULL, &session) == LITRYN_OK);
    litryn_live_report report;
    /* Untrusted, a story composes too, its Lua calls stand-ins (LANGUAGE §9). */
    CHECK(litryn_editor_session_prepare_story(session, 1, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_prepare_story(session, 2, "a", &report) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(!litryn_editor_session_trusted(session) && bytes_are(session, source));
    litryn_editor_command c = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare_story(session, 1, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.optimized);
    litryn_live_edit_target old;
    CHECK(story_caret(session, &old));
    litryn_editor_composition_state state;
    CHECK(litryn_editor_session_paragraph_settings(session, old, &state) == LITRYN_OK &&
          state.paragraphs == 1 && state.spec.composer == LITRYN_COMPOSER_PARAGRAPH);
    CHECK(litryn_editor_session_prepare_story(session, 1, "b", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.optimized);
    litryn_live_snapshot current, retained;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK &&
          current.publication != old.publication && current.generation != old.generation &&
          current.revision == old.revision);
    litryn_live_edit_target other;
    CHECK(litryn_editor_session_paragraph_settings(session, old, &state) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(story_caret(session, &other) &&
          litryn_editor_session_paragraph_settings(session, other, &state) == LITRYN_OK &&
          state.paragraphs == 1 && state.spec.composer == LITRYN_COMPOSER_LINE);
    c = (litryn_editor_command){.sequence = 2,
                                .revision = 1,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .target = old,
                                .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                .text = "X",
                                .length = 1};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed &&
          !litryn_editor_session_history(session).steps && bytes_are(session, source));
    CHECK(litryn_editor_session_prepare_story(session, 1, "missing", &report) == LITRYN_OK &&
          report.status == LITRYN_ERROR_INVALID_ARGUMENT && report.phase != LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.view == current.view && retained.interaction == current.interaction &&
          retained.publication == current.publication);
    CHECK(litryn_editor_session_prepare_story(session, 1, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    c.sequence = 3;
    CHECK(story_caret(session, &c.target));
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 2 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK && receipt.replayed &&
          litryn_editor_session_history(session).steps == 1);
    c.text = "Y";
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    c.text = "X";
    c.sequence = 4;
    c.revision = 2;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
    CHECK(litryn_editor_session_prepare_story(session, 2, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(story_caret(session, &old) && old.revision == 2);
    c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 3 &&
          bytes_are(session, source));
    CHECK(litryn_editor_session_prepare_story(session, 3, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
          story_caret(session, &old));
    c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 4 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare_story(session, 4, "a", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(story_caret(session, &old) && old.revision == 4);
    /* Selection does not import another Source, change trust or enter the journal. */
    CHECK(litryn_editor_session_prepare_story(session, 4, "c", &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_native_edit_view generated;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK &&
          litryn_native_edit_get(current.interaction, &generated) == LITRYN_OK &&
          !generated.count && !generated.targets && bytes_are(session, changed) &&
          litryn_editor_session_trusted(session) &&
          litryn_editor_session_history(session).steps == 1 &&
          litryn_editor_session_history(session).cursor == 1 &&
          litryn_editor_session_projection(session).revision == 4);
    /* A committed source error leaves the last publication detached and exact;
     * it cannot authorize input for the new revision. Undo repairs through the
     * same journal, without granting another document's trust. */
    const litryn_source_projection_info projection = litryn_editor_session_projection(session);
    size_t from = SIZE_MAX;
    for (size_t i = 0; i + 6 <= projection.text_bytes; ++i)
        if (!memcmp(projection.text + i, "XAlpha", 6))
            from = i;
    CHECK(from != SIZE_MAX);
    /* Layout that fails at whatever stands in (3443) refuses the whole publication. The line breaks
     * of what was typed are written as the document's own, CRLF. */
    static const char typed[] = "\n\nX^{a}\n\n";
    static const char refusing[] = "\r\n\r\nX^{a}\r\n\r\n";
    native.fault = &always_fails;
    const size_t refusing_length = sizeof(refusing) - 1;
    const litryn_editor_source_change broken = {from, from + 6, typed, sizeof(typed) - 1};
    c = (litryn_editor_command){.sequence = 7,
                                .revision = 4,
                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                .changes = &broken,
                                .count = 1};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 5);
    char invalid[sizeof(changed) + sizeof(refusing)];
    memcpy(invalid, changed, at);
    memcpy(invalid + at, refusing, refusing_length);
    memcpy(invalid + at + refusing_length, changed + at + 6, sizeof(changed) - at - 6);
    CHECK(bytes_are(session, invalid) && litryn_editor_session_history(session).steps == 2);
    const litryn_result refused = litryn_editor_session_prepare_story(session, 5, "a", &report);
    /* Refused at layout, its text evaluated, with no Lua run for it. */
    native.fault = NULL;
    CHECK(refused == LITRYN_OK && report.phase == LITRYN_LIVE_NATIVE_LAYOUT &&
          report.status == LITRYN_ERROR_LIMIT &&
          report.document.outcome == LITRYN_DOCUMENT_EVALUATED &&
          report.document.runtime.outcome != LITRYN_LUAJIT_COMMAND_ERROR);
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.view == current.view && retained.revision == 4 && bytes_are(session, invalid));
    c = (litryn_editor_command){.sequence = 8,
                                .revision = 5,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .target = old,
                                .text = "Z",
                                .length = 1};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
    c = (litryn_editor_command){.sequence = 9, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 6 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare_story(session, 6, "a", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          story_caret(session, &old) && old.revision == 6);
    CHECK(litryn_editor_session_prepare_story(session, 6, "a", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    const size_t live = memory.live_count;
    /* Each allocation of a repeated preparation refused in turn, until one makes fewer than the
     * one refused (a failed preparation's stores may keep work that later ones need not repeat). */
    size_t sites = 0;
    for (size_t fail = 1;; ++fail)
    {
        const size_t start = memory.attempts;
        memory.fail_on_attempt = start + fail;
        CHECK(litryn_editor_session_prepare_story(session, 6, "a", &report) == LITRYN_OK);
        memory.fail_on_attempt = 0;
        if (memory.attempts - start < fail)
        {
            CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK && fail > 1);
            sites = fail - 1;
            break;
        }
        CHECK(report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK);
        CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
              retained.view == current.view && retained.interaction == current.interaction &&
              retained.publication == current.publication && memory.live_count == live &&
              !memory.metadata_error && bytes_are(session, changed) &&
              litryn_editor_session_history(session).steps == 2 &&
              litryn_editor_session_history(session).cursor == 1 &&
              litryn_editor_session_state(session).revision == 6);
    }
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare_story(session, 6, "b", &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          story_caret(session, &old));
    printf("selected-story session: %zu preparation allocation refusals preserve current owner\n",
           sites);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool publication_caret(litryn_editor_session *session, size_t line, size_t logical,
                              bool after, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && !snap.view &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.framed);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (test_cell(snap.interaction, i / 2).line == line &&
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == logical && stop.after == after)
        {
            *out = (litryn_live_edit_target){snap.epoch,
                                             snap.generation,
                                             snap.revision,
                                             snap.attempt,
                                             snap.publication,
                                             geometry.identity.evaluation,
                                             geometry.identity.resources,
                                             stop.target,
                                             i,
                                             i};
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* What a copy says for a paragraph's end; a line break in it is a line feed. */
#define PARAGRAPH "\xE2\x80\xA9"

static bool publication_extraction(void)
{
    const struct
    {
        const char *body, *plain;
        size_t line, logical;
    } cases[] = {
        {"B\xc3\xa9\\newline()ta\n\nEnd", "B\xc3\xa9\nta" PARAGRAPH "End", 3, 9},
        {"B\xc3\xa9\n\n\\blankline()\n\nEnd", "B\xc3\xa9" PARAGRAPH PARAGRAPH "End", 3, 6},
        {"\\strong{B\xc3\xa9}\\newline()ta\n\nEnd", "B\xc3\xa9\nta" PARAGRAPH "End", 3, 9}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const size_t prefix = (size_t)(strstr(publication_document, "Beta") - publication_document);
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%.*s%s%s", (int)prefix, publication_document,
                       cases[i].body, publication_document + prefix + 4) > 0);
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1942, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_receipt receipt;
        const litryn_editor_command trust = {
            .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_edit_target first, last;
        CHECK(publication_caret(session, 1, 0, false, &first) &&
              publication_caret(session, cases[i].line, cases[i].logical, true, &last));
        litryn_live_edit_target range = first;
        range.focus = last.focus;
        unsigned char output[64] = {0};
        size_t length = 99;
        const size_t allocations = memory.attempts;
        CHECK(litryn_editor_session_extract(session, range, output, sizeof(output), &length) ==
                  LITRYN_OK &&
              length == strlen(cases[i].plain) && !memcmp(output, cases[i].plain, length));
        range = last;
        range.focus = first.focus;
        CHECK(litryn_editor_session_extract(session, range, output, sizeof(output), &length) ==
                  LITRYN_OK &&
              length == strlen(cases[i].plain) && !memcmp(output, cases[i].plain, length) &&
              memory.attempts == allocations && bytes_are(session, source) &&
              litryn_editor_session_history(session).steps == 0);
        CHECK(litryn_editor_session_extract(session, first, output, sizeof(output), &length) ==
                  LITRYN_OK &&
              length == 0);
        litryn_editor_session_destroy(session);
        CHECK(memory.live_count == 0 && !memory.metadata_error);
    }
    return true;
}

static bool publication_multiline(void)
{
    const struct
    {
        const char *payload, *encoded;
        size_t start, end, caret, line;
    } cases[] = {{"a\nb", "a\\newline()b", 1, 1, 4, 2},
                 {"\n", "\\newline()", 1, 1, 2, 2},
                 {"x\n", "x\\newline", 4, 4, 6, 2},
                 {"\n\n", "\\newline\\newline", 0, 4, 2, 3}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(
                  litryn_allocator_system(), 1950, &policy, publication_document,
                  strlen(publication_document), NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_edit_target first, last;
        CHECK(publication_caret(session, 1, cases[i].start, cases[i].start == 4, &first) &&
              publication_caret(session, 1, cases[i].end, cases[i].end != 0, &last));
        command = (litryn_editor_command){.sequence = 2,
                                          .revision = 1,
                                          .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .target = first,
                                          .text = cases[i].payload,
                                          .length = strlen(cases[i].payload)};
        command.target.focus = last.focus;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              litryn_editor_session_history(session).steps == 1);
        const size_t at = (size_t)(strstr(publication_document, "Beta") - publication_document);
        char expected[2048];
        CHECK(snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(at + cases[i].start),
                       publication_document, cases[i].encoded,
                       publication_document + at + cases[i].end) > 0 &&
              bytes_are(session, expected));
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.replayed && litryn_editor_session_history(session).steps == 1);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_snapshot snapshot;
        CHECK(litryn_editor_session_snapshot(session, &snapshot) == LITRYN_OK);
        const size_t found = snapshot_count(&snapshot, "\"relocation\":[");
        const bool relocation = found && found != SIZE_MAX;
        if (!relocation)
            fprintf(stderr, "multiline missing relocation row=%zu lines=%zu\n", i,
                    report.selected_lines);
        CHECK(relocation &&
              publication_caret(session, cases[i].line, cases[i].caret, false, &first));
        /* The relocated empty-line stop must admit a real checked edit, not just
         * a decorative caret. Undo each transaction independently and exactly. */
        command = (litryn_editor_command){.sequence = 3,
                                          .revision = 2,
                                          .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .target = first,
                                          .text = "Z",
                                          .length = 1};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              litryn_editor_session_history(session).steps == 2);
        /* A letter typed after a bare line break brings the `()` that ends its name. */
        char typed[2048];
        const size_t encoded_length = strlen(cases[i].encoded);
        const bool bare =
            encoded_length >= 8 && !strcmp(cases[i].encoded + encoded_length - 8, "\\newline");
        const size_t insertion = at + cases[i].start + encoded_length;
        CHECK(snprintf(typed, sizeof(typed), "%.*s%sZ%s", (int)insertion, expected,
                       bare ? "()" : "", expected + insertion) > 0 &&
              bytes_are(session, typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK &&
              publication_caret(session, cases[i].line, cases[i].caret + 1, true, &last));
        command = (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, expected) &&
              litryn_editor_session_history(session).cursor == 1);
        command = (litryn_editor_command){.sequence = 5, .revision = 4, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, publication_document) &&
              litryn_editor_session_history(session).cursor == 0);
        command = (litryn_editor_command){.sequence = 6, .revision = 5, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, expected) &&
              litryn_editor_session_history(session).cursor == 1);
        litryn_editor_session_destroy(session);
    }
    const char *boundaries[] = {"\\format(font-size:12pt){A }B", "\\strong{A }B",
                                "\\format(font-size:12pt){A } B", "A \\format(font-size:12pt){ B}"};
    /* A line break typed at a scope's edge is `\newline`; a space it would leave at a line's
     * edge is written `\space`, once where two scopes hold it. */
    const char *broken[] = {"\\format(font-size:12pt){A\\space}\\newline()B",
                            "\\strong{A\\space}\\newline()B",
                            "\\format(font-size:12pt){A}\\space\\newline()B",
                            "A\\newline\\space\\format(font-size:12pt){B}"};
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(*boundaries); ++i)
    {
        const size_t at = (size_t)(strstr(publication_document, "Beta") - publication_document);
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%.*s%s%s", (int)at, publication_document,
                       boundaries[i], publication_document + at + 4) > 0);
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1951, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_live_edit_target caret;
        CHECK(publication_caret(session, 1, i == 3 ? 1 : 2, i == 3, &caret));
        command = (litryn_editor_command){.sequence = 2,
                                          .revision = 1,
                                          .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .target = caret,
                                          .text = "\n",
                                          .length = 1};
        char typed[2048];
        CHECK(snprintf(typed, sizeof(typed), "%.*s%s%s", (int)at, publication_document, broken[i],
                       publication_document + at + 4) > 0);
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              bytes_are(session, typed) && litryn_editor_session_history(session).steps == 1);
        command = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, source) &&
              litryn_editor_session_history(session).cursor == 0);
        litryn_editor_session_destroy(session);
    }
    return true;
}

static bool publication_facts(litryn_editor_session *session, test_allocator_state *memory)
{
    litryn_live_snapshot current, retained;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    litryn_vector facts = {0}, other = {0};
    const size_t before = memory->attempts;
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication,
                                      16 * 1024 * 1024, &facts) == LITRYN_OK &&
          facts.length > 56 && !memcmp(facts.data, "LTF1LE\0", 8));
    const size_t sites = memory->attempts - before;
    const size_t live = memory->live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        CHECK(litryn_editor_session_facts(session, current.revision, current.publication,
                                          16 * 1024 * 1024, &other) != LITRYN_OK);
        memory->fail_on_attempt = 0;
        CHECK(!other.data && memory->live_count == live && !memory->metadata_error);
    }
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication,
                                      facts.length - 1, &other) == LITRYN_ERROR_LIMIT &&
          !other.data);
    CHECK(litryn_editor_session_facts(session, current.revision + 1, current.publication,
                                      16 * 1024 * 1024, &other) == LITRYN_ERROR_REVISION_MISMATCH &&
          !other.data);
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication + 1,
                                      16 * 1024 * 1024, &other) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !other.data);
    CHECK(litryn_editor_session_facts(session, current.revision, current.publication, facts.length,
                                      &other) == LITRYN_OK &&
          other.length == facts.length && !memcmp(other.data, facts.data, facts.length));
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.html == current.html && retained.interaction == current.interaction &&
          retained.publication == current.publication);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&other);
    printf("canonical session facts: %zu query allocation refusals, exact repeat and identity "
           "bounds\n",
           sites);
    return true;
}

static bool publication_proof(litryn_editor_session *session, test_allocator_state *memory)
{
    litryn_live_snapshot current, retained;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    litryn_native_preflight report = {0};
    const size_t before = memory->attempts;
    CHECK(litryn_editor_session_preflight(session, current.revision, current.publication,
                                          &report) == LITRYN_OK &&
          report.pages == 1 && report.stories == 3 && !report.blocked);
    const size_t query_sites = memory->attempts - before;
    const size_t live = memory->live_count;
    for (size_t i = 1; i <= query_sites; ++i)
    {
        memory->fail_on_attempt = memory->attempts + i;
        litryn_native_preflight sentinel = {.blocked = 913};
        CHECK(litryn_editor_session_preflight(session, current.revision, current.publication,
                                              &sentinel) != LITRYN_OK &&
              sentinel.blocked == 913);
        memory->fail_on_attempt = 0;
        CHECK(memory->live_count == live && !memory->metadata_error);
    }
    litryn_native_preflight_release(&report);
    const size_t settled = memory->live_count; /* Without the report's flags. */
    for (size_t kind = 0; kind < 2; ++kind)
    {
        const bool pdf = kind == 1;
        const size_t page = pdf ? SIZE_MAX : 0;
        litryn_vector proof = {0}, other = {0};
        const size_t start = memory->attempts;
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf, page,
                                          16 * 1024 * 1024, false, &proof) == LITRYN_OK &&
              proof.length > 80);
        CHECK(!memcmp(proof.data, pdf ? "%PDF-1.7" : "<svg xml", 8));
        const size_t sites = memory->attempts - start;
        const size_t with_proof = memory->live_count;
        for (size_t i = 1; i <= sites; ++i)
        {
            memory->fail_on_attempt = memory->attempts + i;
            CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf,
                                              page, 16 * 1024 * 1024, false, &other) != LITRYN_OK &&
                  !other.data);
            memory->fail_on_attempt = 0;
            CHECK(memory->live_count == with_proof && !memory->metadata_error);
        }
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf, page,
                                          proof.length - 1, false, &other) == LITRYN_ERROR_LIMIT &&
              !other.data);
        CHECK(litryn_editor_session_proof(session, current.revision + 1, current.publication, pdf,
                                          page, proof.length, false,
                                          &other) == LITRYN_ERROR_REVISION_MISMATCH &&
              !other.data);
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication + 1, pdf,
                                          page, proof.length, false,
                                          &other) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !other.data);
        CHECK(litryn_editor_session_proof(session, current.revision, current.publication, pdf, page,
                                          proof.length, false, &other) == LITRYN_OK &&
              other.length == proof.length && !memcmp(other.data, proof.data, proof.length));
        litryn_vector_destroy(&other);
        litryn_vector_destroy(&proof);
        CHECK(memory->live_count == settled);
        printf("current proof %s: %zu allocation refusals, exact repeat, cap and identity guards\n",
               pdf ? "PDF" : "SVG", sites);
    }
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.html == current.html && retained.interaction == current.interaction &&
          retained.publication == current.publication);
    return true;
}

/* Whether `needle` is among the `length` bytes at `bytes`. */
static bool holds_bytes(const void *bytes, size_t length, const char *needle)
{
    const size_t n = strlen(needle);
    for (size_t i = 0; n <= length && i + n <= length; ++i)
    {
        if (!memcmp((const unsigned char *)bytes + i, needle, n))
        {
            return true;
        }
    }
    return false;
}

/* Reflowable export of the current publication (OUTPUT "HTML and EPUB"): what it holds as text
 * only, then an EPUB or the HTML's ZIP archive holding the stories' text; refused alike under each
 * allocation failure, past its cap and for another revision or publication. */
static bool publication_reflowable(litryn_editor_session *session, test_allocator_state *memory)
{
    litryn_live_snapshot current;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    const size_t settled = memory->live_count;
    for (size_t kind = 0; kind < 2; ++kind)
    {
        const bool epub = kind == 0;
        litryn_vector out = {0}, other = {0};
        const size_t start = memory->attempts;
        CHECK(litryn_editor_session_proof_reflowable(session, current.revision, current.publication,
                                                     epub, 1700000000, "Session", 16 * 1024 * 1024,
                                                     false, &out) == LITRYN_OK &&
              out.length > 40);
        const unsigned char *head = out.data;
        CHECK(!memcmp(head, "LTXA1\0\0\0", 8) && !memcmp(head + 16, "PK\3\4", 4));
        for (size_t i = 8; i < 16; ++i)
        {
            CHECK(!head[i]); /* No picture held as text. */
        }
        CHECK(holds_bytes(out.data, out.length, "Alpha") &&
              holds_bytes(out.data, out.length, "Beta") &&
              holds_bytes(out.data, out.length,
                          epub ? "mimetypeapplication/epub+zip" : "index.html"));
        const size_t sites = memory->attempts - start;
        const size_t with_output = memory->live_count;
        for (size_t i = 1; i <= sites; ++i)
        {
            memory->fail_on_attempt = memory->attempts + i;
            CHECK(litryn_editor_session_proof_reflowable(
                      session, current.revision, current.publication, epub, 1700000000, "Session",
                      16 * 1024 * 1024, false, &other) != LITRYN_OK &&
                  !other.data);
            memory->fail_on_attempt = 0;
            CHECK(memory->live_count == with_output && !memory->metadata_error);
        }
        CHECK(litryn_editor_session_proof_reflowable(session, current.revision, current.publication,
                                                     epub, 1700000000, "Session", out.length - 17,
                                                     false, &other) == LITRYN_ERROR_LIMIT &&
              !other.data);
        CHECK(litryn_editor_session_proof_reflowable(
                  session, current.revision + 1, current.publication, epub, 1700000000, "Session",
                  out.length, false, &other) == LITRYN_ERROR_REVISION_MISMATCH &&
              !other.data);
        CHECK(litryn_editor_session_proof_reflowable(
                  session, current.revision, current.publication + 1, epub, 1700000000, "Session",
                  out.length, false, &other) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !other.data);
        CHECK(litryn_editor_session_proof_reflowable(session, current.revision, current.publication,
                                                     epub, 1700000000, "Session", out.length, false,
                                                     &other) == LITRYN_OK &&
              other.length == out.length && !memcmp(other.data, out.data, out.length));
        litryn_vector_destroy(&other);
        litryn_vector_destroy(&out);
        CHECK(memory->live_count == settled);
        printf("current reflowable %s: %zu allocation refusals, exact repeat, cap and identity "
               "guards\n",
               epub ? "EPUB" : "HTML archive", sites);
    }
    return true;
}

/* A story without a frame, one longer than its frame and one with a line higher than its frame
 * block output; a word wider than its frame is written as it runs past it, with a warning. */
static bool publication_blocked_proof(void)
{
    static const char *const written[][2] = {
        {"Alpha", "Alpha"},
        {"Alpha", "Alpha\r\n\r\n\\break\r\n\r\nOmega"},
        {"width:3in,height:2in", "width:3in,height:1pt"},
        {"width:3in,height:2in", "width:1pt,height:2in"},
    };
    const unsigned expected[] = {LITRYN_NATIVE_PROOF_UNPLACED, LITRYN_NATIVE_PROOF_OVERSET,
                                 LITRYN_NATIVE_PROOF_PROBLEM, 0};
    for (size_t variant = 0; variant < 4; ++variant)
    {
        char source[sizeof(publication_document) + 100];
        const char *at = strstr(publication_document, written[variant][0]);
        CHECK(at);
        int n =
            snprintf(source, sizeof(source), "%.*s%s%s", (int)(at - publication_document),
                     publication_document, written[variant][1], at + strlen(written[variant][0]));
        CHECK(n > 0 && (size_t)n < sizeof(source));
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1940, &policy,
                                                      source, (size_t)n, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        if (variant == 0)
        {
            const char *subject = "f";
            litryn_publishing_tree_request removal = {
                .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &subject, .count = 1};
            command = (litryn_editor_command){
                .sequence = 2, .revision = 1, .kind = LITRYN_EDITOR_PAGE_TREE, .tree = &removal};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        litryn_live_report rendered;
        CHECK(litryn_editor_session_prepare(session, &rendered) == LITRYN_OK &&
              rendered.status == LITRYN_OK);
        litryn_live_snapshot current, retained;
        CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
        litryn_native_preflight report;
        CHECK(litryn_editor_session_preflight(session, current.revision, current.publication,
                                              &report) == LITRYN_OK &&
              report.blocked == (expected[variant] != 0) &&
              (report.flags[0] & expected[variant]) == expected[variant] &&
              (report.flags[0] != 0) == (expected[variant] != 0));
        litryn_native_preflight_release(&report);
        for (size_t kind = 0; kind < 2; ++kind)
        {
            litryn_vector output = {.data = source, .length = 913};
            const litryn_result r = litryn_editor_session_proof(
                session, current.revision, current.publication, kind == 1, kind == 1 ? SIZE_MAX : 0,
                16000000, false, &output);
            CHECK(r == (expected[variant] ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
            CHECK((output.data == source && output.length == 913) == (r != LITRYN_OK));
            if (r == LITRYN_OK)
            {
                litryn_vector_destroy(&output);
            }
        }
        CHECK(problems_told(session,
                            LITRYN_PUBLISHING_WARNING_BASE + LITRYN_PUBLISHING_WARNING_OVERFULL,
                            SIZE_MAX, NULL) == !expected[variant]);
        CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
              retained.source == current.source &&
              retained.source_length == current.source_length &&
              retained.publication == current.publication &&
              retained.interaction == current.interaction);
        CHECK(litryn_editor_session_history(session).steps == (variant == 0 ? 1u : 0u) &&
              litryn_editor_session_history(session).cursor == (variant == 0 ? 1u : 0u));
        if (variant == 0)
        {
            command =
                (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, source));
            CHECK(litryn_editor_session_prepare(session, &rendered) == LITRYN_OK &&
                  rendered.status == LITRYN_OK);
            CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK);
            CHECK(litryn_editor_session_preflight(session, retained.revision, retained.publication,
                                                  &report) == LITRYN_OK &&
                  !report.blocked);
            litryn_native_preflight_release(&report);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* What preflight says of the current publication, and what its exports do (OUTPUT "Preflight and
 * proof"): a document with a `problem` is blocked, on its first story alone, and a PDF, a page's
 * SVG, an EPUB and the HTML are refused until asked to write it with its problems; another is free
 * and written either way. What differs is printed with `name`. */
static bool preflight_as_exports(litryn_editor_session *s, const litryn_live_report *report,
                                 bool problem, const char *name)
{
    litryn_native_preflight checked;
    CHECK(litryn_editor_session_preflight(s, report->revision, report->publication, &checked) ==
              LITRYN_OK &&
          checked.stories);
    bool same = checked.blocked == (problem ? 1u : 0u) &&
                checked.flags[0] == (problem ? (unsigned)LITRYN_NATIVE_PROOF_PROBLEM : 0u);
    if (!same)
    {
        fprintf(stderr, "%s: preflight blocks %zu stories, the first with %u\n", name,
                checked.blocked, checked.flags[0]);
    }
    litryn_native_preflight_release(&checked);
    for (size_t form = 0; form < 8; ++form)
    {
        const bool asked = form >= 4;
        litryn_vector out = {0};
        const litryn_result r =
            form % 4 < 2
                ? litryn_editor_session_proof(s, report->revision, report->publication,
                                              form % 4 == 0, form % 4 ? 0 : SIZE_MAX, SIZE_MAX,
                                              asked, &out)
                : litryn_editor_session_proof_reflowable(s, report->revision, report->publication,
                                                         form % 4 == 2, 1700000000, "Session",
                                                         SIZE_MAX, asked, &out);
        const bool refused = r == LITRYN_ERROR_INVALID_ARGUMENT && !out.data;
        const bool written = r == LITRYN_OK && out.length > 80;
        litryn_vector_destroy(&out);
        if (!(problem && !asked ? refused : written))
        {
            fprintf(stderr, "%s: export %zu%s: %d\n", name, form % 4,
                    asked ? " with its problems" : "", (int)r);
            same = false;
        }
    }
    return same;
}

/* Preflight blocks where the exports refuse, whoever finds the problem. In each place text stands
 * (a text, a footnote, a table's cell, a header, a text repeated on every page): a call to no
 * command, one as an option's value, a call with a value in error, one with an option its command
 * has not, and a style's option left out. Taken from the text the document is free of it, the other
 * texts kept, and Undo returns it. */
static bool preflight_blocks_problems(void)
{
    static const struct
    {
        const char *declared, *spelled;
    } problems[] = {
        {"", " \\nosuch{x}"},
        {"", " \\format(tracking: \\gap()){x}"},
        {"", " \\format(font-weight: red){x}"},
        {"", " \\color(nocolour){x}"},
        {"", " \\format(nosuch: 1){x}"},
        {"\\style(loud, font-weight: red)\n", " \\format(loud){x}"},
    };

    for (size_t p = 0; p < sizeof(problems) / sizeof(problems[0]); ++p)
    {
        for (size_t place = 0; place < 5; ++place)
        {
            const char *at[5] = {"", "", "", "", ""};
            at[place] = problems[p].spelled;
            char source[1024];
            const int n = snprintf(
                source, sizeof(source),
                "%s\\artwork(band){\\frame(foot, x: 0.5in, y: 3.4in, width: 3in, height: 0.4in)"
                "{Again%s.}}\n\\paginate(s, width: 4in, height: 4in, margin: 0.8in, "
                "header: {Head%s.}, decorations: [band]){Words%s.\n\n"
                "More\\footnote{A note%s.} of them.\n\n"
                "\\table{\\row{a | b%s.}\n\\row{c | d}}}\n",
                problems[p].declared, at[4], at[3], at[0], at[1], at[2]);
            CHECK(n > 0 && (size_t)n < sizeof(source));
            test_allocator_state memory = {0};
            litryn_live_native_policy native = session_native;
            native.reuse_plans = true;
            litryn_live_policy policy = session_policy();
            policy.native = &native;
            litryn_editor_session *s = NULL;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1941,
                                                          &policy, source, (size_t)n, NULL, 0, NULL,
                                                          &s) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            char name[128];
            snprintf(name, sizeof(name), "%s in place %zu", problems[p].spelled, place);
            CHECK(preflight_as_exports(s, &report, true, name));
            CHECK(replace_in(s, problems[p].spelled, "", 1, &report) &&
                  preflight_as_exports(s, &report, false, "with it taken out"));
            CHECK(undo_step(s, 2, false, &report) && preflight_as_exports(s, &report, true, name));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    }
    return true;
}

/* As preflight_blocks_problems, the problems that are no text's: of the syntax, of a command where
 * it does not belong, a declaration's and an object's that the graph leaves out, a reference's,
 * the composition's, and those in a library's artwork and in an included file; a warning blocks
 * nothing. */
static bool preflight_blocks_every_finder(void)
{
    static const char library[] =
        "\\artwork(mark){\\frame(m, x: 0.5in, y: 0.1in, width: 3in, height: 0.4in)"
        "{Mark \\nosuch{x}}}\n"
        "\\artwork(stamp){\\frame(m, x: 0.5in, y: 0.1in, width: 3in, height: 0.4in)"
        "{Stamp \\color(nocolour){x}}}\n";
    static const char chapter[] = "\\style(loud, font-weight: red)\n"
                                  "\\paginate(one){Words \\format(loud){set} so.}\n";

    static const struct
    {
        const char *source;
        bool problem;
    } documents[] = {
        {"\\paginate(s){Plain \\strong{open.\n\nNext.}\n", true},
        {"\\paginate(s){Plain \\emph{\\heading{H}}.}\n", true},
        {"\\style(fill: red)\n\\paginate(s){Plain.}\n", true},
        {"\\page(p, width: 4in, height: 4in){\n\\rectangle(x: 1in)\n}\n\\paginate(s){Plain.}\n",
         true},
        {"\\paginate(s){Plain \\ref(nowhere).}\n", true},
        {"\\paginate(s){Plain\\footnote{\\table{\\row{a | b}}}.}\n", true},
        {"\\use(house, file: \"house.litryn\")\n"
         "\\paginate(s, width: 4in, height: 4in, decorations: [house.mark]){Plain.}\n",
         true},
        {"\\use(house, file: \"house.litryn\")\n"
         "\\paginate(s, width: 4in, height: 4in, decorations: [house.stamp]){Plain.}\n",
         true},
        {"\\include(\"chapter.litryn\")\n\\paginate(s){Plain.}\n", true},
        {"\\paginate(s){\\figure{\\caption{No picture.}}}\n", false},
    };

    for (size_t d = 0; d < sizeof(documents) / sizeof(documents[0]); ++d)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(
                  test_allocator_make(&memory), 1942, &policy, documents[d].source,
                  strlen(documents[d].source), NULL, 0, NULL, &s) == LITRYN_OK &&
              litryn_editor_session_library_supply(s, "house.litryn", library,
                                                   sizeof(library) - 1) == LITRYN_OK &&
              litryn_editor_session_library_supply(s, "chapter.litryn", chapter,
                                                   sizeof(chapter) - 1) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(preflight_as_exports(s, &report, documents[d].problem, documents[d].source));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool publication_journal(void)
{
    const char *source = publication_document;
    const size_t at = (size_t)(strstr(source, "Beta") - source);
    char changed[sizeof(publication_document) + 1];
    memcpy(changed, source, at);
    changed[at] = 'X';
    memcpy(changed + at + 1, source + at, sizeof(publication_document) - at);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1940, &policy,
                                                  source, sizeof(publication_document) - 1, NULL, 0,
                                                  NULL, &session) == LITRYN_OK);
    litryn_vector refused = {0};
    CHECK(litryn_editor_session_facts(session, 1, 1, 16 * 1024 * 1024, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    litryn_native_preflight unchecked = {.blocked = 913};
    CHECK(litryn_editor_session_preflight(session, 1, 1, &unchecked) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          unchecked.blocked == 913);
    CHECK(litryn_editor_session_proof(session, 1, 1, true, SIZE_MAX, 16000000, false, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    litryn_live_report report;
    /* Untrusted it renders, each Lua call a needs-trust stand-in (LANGUAGE §9). */
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_facts(session, report.revision, report.publication, 1 << 20,
                                      &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_preflight(session, report.revision, report.publication,
                                          &unchecked) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_editor_session_proof(session, report.revision, report.publication, true, 0,
                                      1 << 20, false, &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data && unchecked.blocked == 913);
    litryn_editor_receipt receipt;
    litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.optimized &&
          report.selected_lines == 3);
    CHECK(publication_facts(session, &memory) && publication_proof(session, &memory) &&
          publication_reflowable(session, &memory) && bytes_are(session, source) &&
          litryn_editor_session_history(session).steps == 0);
    litryn_live_snapshot shown;
    CHECK(litryn_editor_session_snapshot(session, &shown) == LITRYN_OK);
    litryn_live_edit_target a, b;
    CHECK(publication_caret(session, 0, 0, false, &a) &&
          publication_caret(session, 1, 0, false, &b));
    CHECK(a.target != b.target && a.evaluation == b.evaluation && a.publication == b.publication);
    /* Extraction uses real current native stops, not source slicing or browser
     * text geometry. A small destination never receives a partial copy. */
    litryn_live_edit_target end;
    CHECK(publication_caret(session, 1, 4, true, &end));
    litryn_live_edit_target selected = b;
    selected.focus = end.focus;
    size_t copied = 77;
    unsigned char copied_text[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(litryn_editor_session_extract(session, selected, NULL, 0, &copied) == LITRYN_OK &&
          copied == 4);
    copied = 77;
    CHECK(litryn_editor_session_extract(session, selected, copied_text, 3, &copied) ==
              LITRYN_ERROR_LIMIT &&
          copied == 77 && copied_text[0] == 1 && copied_text[3] == 4);
    CHECK(litryn_editor_session_extract(session, selected, copied_text, sizeof(copied_text),
                                        &copied) == LITRYN_OK &&
          copied == 4 && !memcmp(copied_text, "Beta", 4) && copied_text[4] == 5 &&
          litryn_editor_session_history(session).steps == 0);
    selected.focus = a.focus;
    copied = 77;
    CHECK(litryn_editor_session_extract(session, selected, copied_text, sizeof(copied_text),
                                        &copied) == LITRYN_ERROR_INVALID_ARGUMENT &&
          copied == 77);
    selected = b;
    selected.revision++;
    CHECK(litryn_editor_session_extract(session, selected, NULL, 0, &copied) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          copied == 77);
    /* Crossing stories never turns coincident logical offsets into one source range. */
    command = (litryn_editor_command){.sequence = 2,
                                      .revision = 1,
                                      .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                      .target = a,
                                      .text = "X",
                                      .length = 1};
    command.target.focus = b.focus;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.update.committed &&
          bytes_are(session, source));
    command.sequence = 3;
    command.target = b;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 2 &&
          bytes_are(session, changed));
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.replayed && litryn_editor_session_history(session).steps == 1);
    /* Export straight after an edit: the publication shown is no longer the source's, so neither
     * its revision nor the new one with it is exported; once composed, the new one is. */
    litryn_vector exported = {0};
    CHECK(litryn_editor_session_proof_reflowable(session, shown.revision, shown.publication, true,
                                                 1700000000, "Session", 1 << 24, false,
                                                 &exported) == LITRYN_ERROR_REVISION_MISMATCH &&
          litryn_editor_session_proof_reflowable(session, 2, shown.publication, true, 1700000000,
                                                 "Session", 1 << 24, false,
                                                 &exported) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !exported.data);
    command.text = "Y";
    CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    command.text = "X";
    command.sequence = 4;
    command.revision = 2;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && publication_caret(session, 1, 0, false, &b) &&
          b.revision == 2);
    CHECK(litryn_editor_session_proof_reflowable(session, report.revision, report.publication,
                                                 false, 1700000000, "Session", 1 << 24, false,
                                                 &exported) == LITRYN_OK &&
          holds_bytes(exported.data, exported.length, "XBeta"));
    litryn_vector_destroy(&exported);
    command = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, source));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    command = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    /* A current source-only reveal returns global stops in the correct child. */
    const litryn_source_projection_info projection = litryn_editor_session_projection(session);
    size_t from = SIZE_MAX;
    for (size_t i = 0; i + 5 <= projection.text_bytes; ++i)
    {
        if (!memcmp(projection.text + i, "XBeta", 5))
        {
            from = i;
            break;
        }
    }
    CHECK(from != SIZE_MAX);
    command = (litryn_editor_command){.revision = 4, .from = from, .to = from + 5};
    CHECK(litryn_editor_session_reveal(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection &&
          receipt.reveal.target != a.target && receipt.reveal.revision == 4);
    command.sequence = 7;
    command.kind = LITRYN_EDITOR_SET_FORMAT;
    command.wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
    command.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed &&
          litryn_editor_session_history(session).steps == 2);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    command = (litryn_editor_command){.sequence = 8, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    /* Generated paint has a source-reveal component, but no editable target. */
    litryn_live_snapshot current, retained;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK && !current.view &&
          litryn_native_edit_get(current.interaction, &geometry) == LITRYN_OK &&
          geometry.lines == 3);
    for (size_t i = 0; i < geometry.count; ++i)
    {
        CHECK(test_cell(current.interaction, i).line != 2);
    }
    command = (litryn_editor_command){.revision = 6,
                                      .reveal_component = true,
                                      .target = {current.epoch, current.generation,
                                                 current.revision, current.attempt,
                                                 current.publication, geometry.identity.evaluation,
                                                 geometry.identity.resources, 0, 0, 0}};
    CHECK(litryn_editor_session_reveal(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection);
    /* Repeated complete prepare is history-neutral and allocations cannot replace last-good on
     * failure: each of its allocations refused in turn, until one prepare makes fewer than the
     * one refused (a failed prepare's stores may keep work that later prepares then need not
     * repeat, so the count is the prepare's own). */
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK);
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    const size_t live = memory.live_count;
    size_t sites = 0;
    for (size_t i = 1;; ++i)
    {
        const size_t start = memory.attempts;
        memory.fail_on_attempt = start + i;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        memory.fail_on_attempt = 0;
        if (memory.attempts - start < i)
        {
            CHECK(report.status == LITRYN_OK && i > 1);
            sites = i - 1;
            break;
        }
        CHECK(report.status != LITRYN_OK);
        CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
              retained.html == current.html && retained.interaction == current.interaction &&
              retained.publication == current.publication && memory.live_count == live &&
              !memory.metadata_error && bytes_are(session, changed) &&
              litryn_editor_session_history(session).steps == 2 &&
              litryn_editor_session_history(session).cursor == 1);
    }
    CHECK(litryn_editor_session_snapshot(session, &current) == LITRYN_OK);
    /* Layout that fails at whatever stands in (3443) refuses the whole publication. */
    static const char refusing[] = "\n\nX^{a}\n\n";
    const litryn_editor_source_change invalid = {from, from + 5, refusing, sizeof(refusing) - 1};
    command = (litryn_editor_command){.sequence = 9,
                                      .revision = 6,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &invalid,
                                      .count = 1};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.update.revision == 7);
    native.fault = &always_fails;
    const litryn_result left = litryn_editor_session_prepare(session, &report);
    native.fault = NULL;
    CHECK(left == LITRYN_OK && report.status == LITRYN_ERROR_LIMIT &&
          report.phase == LITRYN_LIVE_NATIVE_LAYOUT &&
          report.document.outcome == LITRYN_DOCUMENT_EVALUATED);
    CHECK(litryn_editor_session_snapshot(session, &retained) == LITRYN_OK &&
          retained.html == current.html && retained.interaction == current.interaction &&
          retained.revision == 6);
    CHECK(litryn_editor_session_facts(session, 7, retained.publication, 16 * 1024 * 1024,
                                      &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !refused.data);
    command = (litryn_editor_command){.sequence = 10, .revision = 7, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && bytes_are(session, changed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && publication_caret(session, 1, 0, false, &b) &&
          b.revision == 8);
    printf("complete-publication session: cross-story refusal, second-story edit/reveal/format, "
           "replay, Undo/Redo, generated refusal, %zu preparation failures\n",
           sites);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool named_selection_journal(bool paragraph)
{
    char source[2048];
    const char *at = strstr(publication_document, "\\page(");
    CHECK(at && snprintf(source, sizeof(source), "%.*s\\style(accent,font-size:18pt)\r\n%s",
                         (int)(at - publication_document), publication_document, at) > 0);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1960, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        const litryn_result prepared = litryn_editor_session_prepare(session, &report);
        if (prepared != LITRYN_OK || report.status != LITRYN_OK)
        {
            fprintf(stderr,
                    "named selection setup: result=%d phase=%d status=%d metadata=%d live=%zu\n",
                    (int)prepared, (int)report.phase, (int)report.status, memory.metadata_error,
                    memory.live_count);
        }
        CHECK(prepared == LITRYN_OK && report.status == LITRYN_OK);
        litryn_live_edit_target start, end;
        CHECK(publication_caret(session, 1, 0, false, &start) &&
              publication_caret(session, 1, 4, true, &end));
        start.focus = end.focus;
        command = (litryn_editor_command){.sequence = 2,
                                          .revision = 1,
                                          .kind = paragraph ? LITRYN_EDITOR_PARAGRAPH_STYLE
                                                            : LITRYN_EDITOR_TEXT_STYLE,
                                          .format_visual = true,
                                          .style = "accent",
                                          .target = start};
        const size_t before = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = before + failure;
        }
        const litryn_result status = litryn_editor_session_execute(session, &command, &receipt);
        if (!failure)
        {
            sites = memory.attempts - before;
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(failure && bytes_are(session, source) &&
                  !litryn_editor_session_history(session).steps);
        }
        else
        {
            CHECK(status == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed &&
                  receipt.update.revision == 2 &&
                  litryn_editor_session_history(session).steps == 1);
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            command.style = "Xccent";
            CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            command.style = "accent";
            command.sequence = 3;
            command.revision = 2;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            command =
                (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, source));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("named native selection journal: exact replay, changed duplicate/stale refusal, Undo, "
           "%zu allocation sites\n",
           sites);
    return true;
}

/* Pages of the prepared current revision; generated pages are derived. */
static size_t prepared_pages(litryn_editor_session *s, litryn_live_report *report)
{
    if (litryn_editor_session_prepare(s, report) != LITRYN_OK ||
        report->phase != LITRYN_LIVE_READY || report->status != LITRYN_OK)
        return 0;
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    size_t pages = 0;
    if (litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
            LITRYN_OK &&
        graph.outcome == LITRYN_PUBLISHING_READY &&
        litryn_publishing_get(graph.result, &view) == LITRYN_OK)
        pages = view.page_count;
    litryn_publishing_report_destroy(&graph);
    return pages;
}

/* Composition needs evaluation trust; this source has no Lua to run. */
static bool trusted_session(test_allocator_state *memory, const char *source, size_t length,
                            litryn_editor_session **out)
{
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), 77, &policy, source,
                                                  length, NULL, 0, NULL, out) == LITRYN_OK);
    const litryn_editor_command trust = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(*out, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_trusted(*out));
    return true;
}

static const char fit_document[] =
    "\\page(a,width:6in,height:9in){\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:0.25in)\n"
    "}\n"
    "\\story(s,through:[f]){One story line that needs more than a single short frame to hold "
    "every one of its words, so that the last frame of this finite thread is overset before the "
    "action.}\n"
    "\n";

static litryn_editor_command fit_command(litryn_u64 sequence, litryn_u64 revision)
{
    return (litryn_editor_command){.sequence = sequence,
                                   .revision = revision,
                                   .kind = LITRYN_EDITOR_FRAME_FIT,
                                   .text = "f",
                                   .length = 1,
                                   .composition_value = LITRYN_FRAME_FIT_HEIGHT};
}

/* A plan is bound to what it measured: any later source change, also one that
 * restores the same bytes at a new revision, refuses it before the journal. */
static bool fit_plan_binding(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(trusted_session(&memory, fit_document, sizeof(fit_document) - 1, &s));
    litryn_frame_fit_plan plan = {0};
    CHECK(litryn_editor_session_frame_fit(s, 1, LITRYN_FRAME_FIT_HEIGHT, "f", false, &plan) ==
              LITRYN_OK &&
          plan.outcome == LITRYN_FRAME_FIT_READY && plan.edits.length == 1 && plan.probes >= 3);
    const litryn_editor_source_change typed = {0, 0, "\n", 1};
    litryn_editor_command c = {.sequence = 2,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &typed,
                               .count = 1};
    litryn_editor_receipt r = {0};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK);
    c = fit_command(3, 2);
    c.fit_plan = &plan;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
          r.status == LITRYN_ERROR_REVISION_MISMATCH && r.fit_outcome == LITRYN_FRAME_FIT_STALE &&
          !r.update.committed && litryn_editor_session_history(s).steps == 1);
    c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          bytes_are(s, fit_document));
    c = fit_command(5, 3);
    c.fit_plan = &plan;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
          r.status == LITRYN_ERROR_REVISION_MISMATCH && bytes_are(s, fit_document));
    litryn_frame_fit_plan_destroy(&plan);
    /* A fresh plan at the current revision commits as one step; Undo is exact. */
    const size_t cursor = litryn_editor_session_history(s).cursor;
    plan = (litryn_frame_fit_plan){0};
    CHECK(litryn_editor_session_frame_fit(s, 3, LITRYN_FRAME_FIT_HEIGHT, "f", false, &plan) ==
          LITRYN_OK);
    c = fit_command(6, 3);
    c.fit_plan = &plan;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && litryn_editor_session_history(s).cursor == cursor + 1);
    litryn_frame_fit_plan_destroy(&plan);
    c = (litryn_editor_command){.sequence = 7, .revision = 4, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && bytes_are(s, fit_document));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Fit gives the frame the least height on which all of its text has the room it is written for: a
 * line no higher than the frame, a table's rows below its header row again. What no frame has room
 * for however high this one is keeps none from being found. */
static bool fit_gives_room(void)
{
#define FIT_PAGE(first, last) \
    "\\page(a,width:6in,height:9in){\\frame(e,x:1in,y:0in,width:2in,height:" first ",inset:0in)\n" \
    "\\frame(f,x:3in,y:1in,width:2in,height:" last ",inset:0in)}\n\\story(s,through:[e,f]){"

    static const struct
    {
        const char *source, *height;
        size_t problem; /* The one listed after it, zero for none. */
    } cases[] = {
        {FIT_PAGE("0.2in", "2pt") "One line.\n\nAnother.}\n", "height:15pt", 0},
        {FIT_PAGE("0.8in", "10pt") "\\table(header-rows:1,cell-inset:0pt){\\row{Head\\newline()2 | "
                                   "h}\n\\row{A | B}\n\\row{C | D}\n\\row{E | F}}}\n",
         "height:44pt", 0},
        {FIT_PAGE("0.2in", "2pt") "\\rectangle(width:1in,height:8.5in)\n\nOne line.}\n",
         "height:15pt", 3091},
    };

#undef FIT_PAGE
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, cases[i].source, strlen(cases[i].source), &s));
        const litryn_editor_command c = fit_command(2, 1);
        litryn_editor_receipt r = {0};
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.fit_outcome == LITRYN_FRAME_FIT_READY && r.update.committed &&
              litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        litryn_editor_problem out[4];
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 4);
        char text[1024];
        size_t length;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        CHECK(length < sizeof(text));
        memcpy(text, bytes, length);
        text[length] = 0;
        const char *frame = strstr(text, "\\frame(f");
        if (!frame || !strstr(frame, cases[i].height) || count != (cases[i].problem != 0))
            fprintf(stderr, "fit %zu: %zu problems, the first %zu\n%s\n", i, count,
                    count ? out[0].code : 0, text);
        CHECK(frame && strstr(frame, cases[i].height) && count == (cases[i].problem != 0) &&
              (!count || out[0].code == cases[i].problem));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* The pages that take a text's rest hold its last frame again with its own `inset:`, also where
 * words were typed before the frame since its graph was made. */
static bool fit_pages_after_typing(void)
{
    static const char source[] =
        "\\story(s,through:[f]){One story line that needs more than a single short frame to hold "
        "every one of its words.}\n"
        "\\page(a,width:6in,height:9in){\n"
        "  \\frame(f,x:1in,y:1in,width:2in,height:0.3in,inset:0.05in)\n"
        "}\n";
    litryn_live_native_policy kept = session_native;
    kept.reuse_plans = kept.update_sections = kept.glyph_runs = true;
    kept.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    kept.retention_allocator = litryn_allocator_system();
    litryn_live_policy policy = session_policy();
    policy.native = &kept;
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 77, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    const litryn_editor_source_change typed = {22, 22, "Typed before it. ", 17};
    litryn_editor_command c = {.sequence = 1,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &typed,
                               .count = 1};
    litryn_editor_receipt r = {0};
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    c = fit_command(2, 2);
    c.composition_value = LITRYN_FRAME_FIT_EXTEND;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.fit_added >= 1);
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
    const char *first = strstr(bytes, "inset");
    const char *again = first ? strstr(first + 1, "inset") : NULL;
    CHECK(again && (!strncmp(again, "inset: 0.05in", 13) || !strncmp(again, "inset:0.05in", 12)));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Sampled: every site below repeats whole compositions. Failure anywhere in the
 * measurement or the commit is either a complete step or no observable change. */
static bool fit_allocation_failures(void)
{
    enum
    {
        stride = 601
    };

    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; failure += failure ? stride : 1)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, fit_document, sizeof(fit_document) - 1, &s));
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_command c = fit_command(2, 1);
        c.composition_value = LITRYN_FRAME_FIT_EXTEND;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed &&
                  r.fit_added >= 1);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, fit_document) && litryn_editor_session_history(s).steps == 0);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK &&
                  litryn_editor_session_history(s).steps == 1);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("frame fit: %zu allocation sites sampled, atomic source/history or no effect\n", sites);
    return true;
}

static const char prose_closing[] = "}\n";

static size_t prose_document(char *out, size_t capacity, size_t words)
{
    size_t n = (size_t)snprintf(
        out, capacity, "\\style(basic,font-size:11pt)\n\\document(style:basic)\n\n\\paginate(s){");
    for (size_t i = 0; i < words && n < capacity; ++i)
        n += (size_t)snprintf(out + n, capacity - n, "%s%s%zu", i ? (i % 40 ? " " : ".\n\n") : "",
                              "word", i);
    n += (size_t)snprintf(out + n, capacity - n, "%s", prose_closing);
    return n;
}

/* Typing across a page boundary grows a flow's generated pages;
 * Undo restores the source bytes, and recomposition restores the page count. */
static bool continuation_journal(void)
{
    enum
    {
        capacity = 32768
    };

    static char source[capacity];
    test_allocator_state memory = {0};
    litryn_live_report report;
    /* Find the longest story that still fits on the first generated page. */
    size_t low = 40, high = 2000;
    while (low + 1 < high)
    {
        const size_t middle = (low + high) / 2;
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, source, prose_document(source, capacity, middle), &s));
        const size_t pages = prepared_pages(s, &report);
        CHECK(pages >= 1);
        *(pages == 1 ? &low : &high) = middle;
        litryn_editor_session_destroy(s);
    }
    /* Typing the next word is exactly the difference to the first two-page text. */
    static char longer[capacity];
    const size_t grown = prose_document(longer, capacity, low + 1);
    const size_t length = prose_document(source, capacity, low);
    const size_t body = length - (sizeof(prose_closing) - 1);
    CHECK(grown > length && !memcmp(longer, source, body));
    litryn_editor_session *s = NULL;
    CHECK(trusted_session(&memory, source, length, &s));
    CHECK(prepared_pages(s, &report) == 1 && report.flow_outcome == 0);
    const litryn_editor_source_change typed = {body, body, longer + body, grown - length};
    litryn_editor_command c = {.sequence = 2,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &typed,
                               .count = 1};
    litryn_editor_receipt r;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.update.revision == 2);
    CHECK(prepared_pages(s, &report) == 2 && report.flow_outcome == 0);
    c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK);
    size_t n = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
    CHECK(n == length && !memcmp(bytes, source, length));
    CHECK(litryn_editor_session_history(s).steps == 1 &&
          litryn_editor_session_history(s).cursor == 0);
    CHECK(prepared_pages(s, &report) == 1);
    litryn_editor_session_destroy(s);

    CHECK(!memory.live_count && !memory.metadata_error);
    printf("continuation journal: page boundary at %zu words; typing grows, Undo restores\n", low);
    return true;
}

/* A style's limit joins a composition record that already names its composer. */
static bool style_limit_beside_composer(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    static const char source[] = "\\style(basic,align:justify)\n"
                                 "\\document(style:basic)\n"
                                 "\\style(body,composer:paragraph)\n"
                                 "\\paginate(s){\\block(body){Words.}}\n";
    CHECK(trusted_session(&memory, source, sizeof(source) - 1, &s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_editor_command c = {.sequence = 10,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                               .composition_field = LITRYN_COMPOSITION_WORD_SPACING_MAX,
                               .composition_amount = 120};
    c.style = "body";
    litryn_editor_receipt receipt;
    const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
    if (r != LITRYN_OK || receipt.status != LITRYN_OK)
        fprintf(stderr, "style limit: %d status %d\n", (int)r, (int)receipt.status);
    CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(session_holds(s, "\\style(body,word-spacing:(max:120%),composer:paragraph)"));
    /* Removing a field beside the composer keeps the composer. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    litryn_editor_command other = {.sequence = 11,
                                   .revision = 2,
                                   .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                   .composition_field = LITRYN_COMPOSITION_HYPHENATION,
                                   .composition_amount = 1};
    other.style = "body";
    CHECK(litryn_editor_session_execute(s, &other, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    other = (litryn_editor_command){.sequence = 12,
                                    .revision = 3,
                                    .kind = LITRYN_EDITOR_STYLE_COMPOSITION,
                                    .composition_field = LITRYN_COMPOSITION_HYPHENATION,
                                    .composition_inherit = true};
    other.style = "body";
    CHECK(litryn_editor_session_execute(s, &other, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(session_holds(s, "\\style(body,word-spacing:(max:120%),composer:paragraph)"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A literal payload takes visual typing, and its delimiters grow when typing would close it. */
static bool literal_visual_edits(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    static const char source[] =
        "\\story(s,through:[f]){Run \\verb[[abc]] more.}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:2in)}\n";
    CHECK(trusted_session(&memory, source, sizeof(source) - 1, &s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target at;
    litryn_u64 sequence = 10, revision = 1;
    litryn_editor_receipt receipt;
#define TYPE(text_, action_, logical_, after_, expected) \
    do \
    { \
        CHECK(publication_caret(s, 0, (logical_), (after_), &at)); \
        litryn_editor_command c = {.sequence = ++sequence, \
                                   .revision = revision, \
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT, \
                                   .target = at, \
                                   .action = (action_), \
                                   .text = (text_), \
                                   .length = strlen(text_)}; \
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && \
              receipt.status == LITRYN_OK); \
        ++revision; \
        CHECK(session_holds(s, (expected))); \
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && \
              report.phase == LITRYN_LIVE_READY); \
    } while (0)
    /* "Run abc more.": logical 4 is before a; 7 is after c. */
    TYPE("x", LITRYN_LIVE_EDIT_REPLACE_RANGE, 5, false, "\\verb[[axbc]]");
    TYPE("]]", LITRYN_LIVE_EDIT_REPLACE_RANGE, 6, false, "\\verb[=[ax]]bc]=]");
    /* A partial closer at the end would join the real one. */
    TYPE("", LITRYN_LIVE_EDIT_DELETE_FORWARD, 8, false, "\\verb[=[ax]]c]=]");
    litryn_editor_command undo = {
        .sequence = ++sequence, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    undo = (litryn_editor_command){
        .sequence = ++sequence, .revision = ++revision, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(session_holds(s, "\\verb[[axbc]]"));
    litryn_editor_session_destroy(s);
    /* A brace-literal body stays braced while its braces balance; a lone brace makes it a literal
     * group, which stays one. Text typed at the closer stays inside, and Enter there parts the
     * paragraph behind the code. */
    static const char braced[] =
        "\\story(s,through:[f]){Run \\verb{abc} more.}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:2in)}\n";
    CHECK(trusted_session(&memory, braced, sizeof(braced) - 1, &s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    revision = 1;
    TYPE("{}", LITRYN_LIVE_EDIT_REPLACE_RANGE, 5, false, "\\verb{a{}bc} more");
    TYPE("}", LITRYN_LIVE_EDIT_REPLACE_RANGE, 9, true, "\\verb[[a{}bc}]] more");
    TYPE("", LITRYN_LIVE_EDIT_DELETE_BACKWARD, 10, true, "\\verb[[a{}bc]] more");
    TYPE("", LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, 9, true, "\\verb[[a{}bc]]\n\n more");
    for (int i = 0; i < 4; ++i)
    {
        undo = (litryn_editor_command){
            .sequence = ++sequence, .revision = revision++, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(bytes_are(s, braced));
    litryn_editor_session_destroy(s);
    /* A long delimiter is text too. Typing its closer at the end of the body
     * grows the delimiter without changing the existing payload or losing Undo. */
#define LEVEL "================================================================"
    static const char wide[] = "\\paginate(s){Run \\verb[" LEVEL "[abc]" LEVEL "] more.}\n";
    CHECK(trusted_session(&memory, wide, sizeof(wide) - 1, &s));
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    revision = 1;
    TYPE("]" LEVEL "]", LITRYN_LIVE_EDIT_REPLACE_RANGE, 7, true,
         "\\verb[=" LEVEL "[abc]" LEVEL "]]=" LEVEL "] more.");
#undef LEVEL
#undef TYPE
    undo = (litryn_editor_command){
        .sequence = ++sequence, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, wide));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS literal payloads take typing, with safe delimiters and exact Undo");
    return true;
}

/* Enter at the native caret beside a space in a story: the space stays where it is written; Undo
 * and Redo restore exact bytes. */
static bool whitespace_enter_journal(void)
{
    test_allocator_state memory = {0};
    const char original[] = "\\paginate(s){Hello world}\n";
    /* The space stays where it is written: starting the next paragraph (Enter before it) or
     * ending this one (after it), where it shows nothing. */
    const char *const splits[] = {"\\paginate(s){Hello\n"
                                  "\n"
                                  " world}\n",
                                  "\\paginate(s){Hello \n"
                                  "\n"
                                  "world}\n"};
    for (unsigned side = 0; side < 2; ++side)
    {
        const char *const split = splits[side];
        litryn_editor_session *s = NULL;
        CHECK(trusted_session(&memory, original, sizeof(original) - 1, &s));
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        /* Before the space (after "Hello") or after it (before "world"). */
        const size_t logical = side ? 6 : 5;
        litryn_live_edit_target target = {0};
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.logical == logical && stop.after == (side == 0))
            {
                target = (litryn_live_edit_target){snap.epoch,
                                                   snap.generation,
                                                   snap.revision,
                                                   snap.attempt,
                                                   snap.publication,
                                                   geometry.identity.evaluation,
                                                   geometry.identity.resources,
                                                   stop.target,
                                                   i,
                                                   i};
                found = true;
            }
        }
        CHECK(found);
        litryn_editor_command c = {.sequence = 2,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = target,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt r;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, split));
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, original));
        c = (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, split));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Backspace at the caret Enter left gives the bytes back, the space where it was. */
        litryn_live_edit_target caret;
        CHECK(settled_caret(s, &caret));
        c = (litryn_editor_command){.sequence = 5,
                                    .revision = 4,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .target = caret,
                                    .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, original));
        c = (litryn_editor_command){.sequence = 6, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, split));
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("whitespace Enter: the space stays as written; Backspace gives the bytes back; exact "
           "Undo/Redo\n");
    return true;
}

/* Repeated typing at the caret keeps a caret when the typed space ends up
 * hanging at a soft line end: its exact-affinity stop is suppressed, and the
 * one stop at the same source position (the next line start) is relocated. */
static bool typed_space_relocation(void)
{
    test_allocator_state memory = {0};
    const char original[] = "\\paginate(s,width:2in,height:6in,margin:0in){Alpha beta gamma.}\n"
                            "\n";
    litryn_editor_session *s = NULL;
    CHECK(trusted_session(&memory, original, sizeof(original) - 1, &s));
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_live_edit_target target = {0};
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < geometry.count * 2 && !found; ++i)
        {
            litryn_native_edit_stop stop;
            found = litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                        LITRYN_OK &&
                    stop.logical == 6 && !stop.after;
            if (found)
                target = (litryn_live_edit_target){snap.epoch,
                                                   snap.generation,
                                                   snap.revision,
                                                   snap.attempt,
                                                   snap.publication,
                                                   geometry.identity.evaluation,
                                                   geometry.identity.resources,
                                                   stop.target,
                                                   i,
                                                   i};
        }
        CHECK(found); /* Before "beta". */
    }
    size_t wrapped = 0;
    for (size_t i = 0; i < 48; ++i)
    {
        litryn_editor_command c = {.sequence = 2 + i,
                                   .revision = 1 + i,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = target,
                                   .text = "ab ",
                                   .length = 3};
        litryn_editor_receipt r;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        CHECK(relocated_caret(s, &target));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_stop stop;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_stop_get(snap.interaction, geometry.identity, target.anchor,
                                          &stop) == LITRYN_OK);
        /* After a typed space the exact stop follows it; a hanging space has
         * none, so the caret is the stop before the next line's first cluster. */
        wrapped += !stop.after;
    }
    CHECK(wrapped > 0);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("typed space at a soft line end relocates the caret to the next line\n");
    return true;
}

/* Trying the last ready page counts is an exactness proof, never a guess: an edit that
 * keeps the count skips sizing. One that changes it is composed again at the counts the first
 * composition implies, kept only when that is exact (1 exact, 2 rejected and sized, 3 exact at
 * the implied counts), and every result equals composing the same bytes cold. A composition at
 * counts that are not exact stops once its lines are placed. */
static bool flow_counts_with(litryn_publication_reuse reuse)
{
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    litryn_stage_work work = {0};
    native.work = &work;
    native.retention_allocator = litryn_allocator_system();
    native.publication_reuse = (int)reuse;
    litryn_live_policy policy = session_policy();
    policy.native = &native;

    enum
    {
        CAP = 200000
    };

    static char source[CAP];
    size_t length = (size_t)snprintf(source, CAP, "\\paginate(s){");
    const size_t body = length;
    for (int i = 0; i < 70; ++i)
    {
        length += (size_t)snprintf(source + length, CAP - length,
                                   "Paragraph %d of the flow has enough words to wrap across "
                                   "several lines of the generated page body.\n\n",
                                   i);
    }
    length += (size_t)snprintf(source + length, CAP - length, "}\n");
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy, source,
                                                  length, NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          report.flow_speculation == 0 && report.text_items_made == 70);
    litryn_u64 revision = report.revision;
    litryn_u64 sequence = 0;
    const size_t half = length / 2;
    static char headings[4096];
    /* Each heading on a physical line of its own, the first after the story's opening brace. */
    headings[0] = '\n';
    for (size_t at = 1, i = 0; i < 16; ++i)
    {
        at += (size_t)snprintf(headings + at, sizeof(headings) - at,
                               "\\heading(level: 1, font-size: 2em){Part %zu}\n\n", i);
    }

    const struct
    {
        size_t from, to;
        const char *text;
        unsigned speculation;
    } edits[] = {
        /* One letter: same pages. */
        {body, body, "Z", 1},
        /* Half the document: fewer pages, as many as the first composition used. */
        {body + 1, half, "", 3},
        /* The same page count again: exact from the shrunken counts. */
        {body + 1, body + 1, "Y", 1},
    };

    for (size_t e = 0; e < sizeof(edits) / sizeof(edits[0]); ++e)
    {
        work = (litryn_stage_work){0};
        const size_t text = strlen(edits[e].text);
        const litryn_editor_source_change change = {edits[e].from, edits[e].to, edits[e].text,
                                                    text};
        litryn_editor_command command = {.sequence = ++sequence,
                                         .revision = revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        revision = receipt.update.revision;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        if (report.flow_speculation != edits[e].speculation)
        {
            fprintf(stderr, "flow counts edit=%zu speculation=%u\n", e, report.flow_speculation);
        }
        CHECK(report.flow_speculation == edits[e].speculation);
        /* Changing the occurrence counts never changes an authored item. */
        const size_t builds =
            reuse == LITRYN_PUBLICATION_REUSE_OFF && edits[e].speculation == 3 ? 2 : 1;
        CHECK(report.text_items_made > 0);
        /* A letter that keeps the page count needs only the new text.
         * Different occurrence counts require a new graph. */
        const bool kept = reuse != LITRYN_PUBLICATION_REUSE_OFF && edits[e].speculation == 1;
        CHECK(kept ? work.stage[LITRYN_STAGE_GRAPH].made == work.graph_text_made
                   : work.stage[LITRYN_STAGE_GRAPH].made > work.graph_text_made);
        CHECK(work.graph_text_made == builds * report.text_items_made);
        CHECK(report.flow_speculation_stops == (edits[e].speculation == 3));
        CHECK(equals_cold(s, &report));
    }
    /* Undo restores the removed half: the overset first composition's lines at its rate of
     * lines per page imply the counts, exact and equal to cold. */
    work = (litryn_stage_work){0};
    for (int undo = 0; undo < 2; ++undo)
    {
        litryn_editor_command command = {
            .sequence = ++sequence, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        revision = receipt.update.revision;
    }
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.flow_speculation == 3 &&
          report.flow_speculation_stops == 1);
    CHECK(report.status == LITRYN_OK && report.text_items_made > 0);
    CHECK(work.graph_text_made ==
          (reuse == LITRYN_PUBLICATION_REUSE_OFF ? 2 : 1) * report.text_items_made);
    CHECK(equals_cold(s, &report));
    /* Add pages at the last paragraph and undo. Both trials must keep the original
     * prefix. The displayed bytes must agree with a new session in either direction. */
    char extra[512];
    size_t written = 0;
    for (size_t i = 0; i < 30; ++i)
    {
        written += (size_t)snprintf(extra + written, sizeof(extra) - written, "\n\nLine %zu", i);
    }
    const size_t near_end = length - 4;
    const litryn_editor_source_change append = {near_end, near_end, extra, written};
    for (size_t undo = 0; undo < 2; ++undo)
    {
        work = (litryn_stage_work){0};
        litryn_editor_command edit = {.sequence = ++sequence,
                                      .revision = revision,
                                      .kind = undo ? LITRYN_EDITOR_UNDO : LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = undo ? NULL : &append,
                                      .count = undo ? 0 : 1};
        litryn_editor_receipt response;
        CHECK(litryn_editor_session_execute(s, &edit, &response) == LITRYN_OK &&
              response.status == LITRYN_OK);
        revision = response.update.revision;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(report.flow_speculation == 3 && report.flow_speculation_stops == 1);
        CHECK(work.graph_text_made ==
              (reuse == LITRYN_PUBLICATION_REUSE_OFF ? 2 : 1) * report.text_items_made);
        if (reuse != LITRYN_PUBLICATION_REUSE_OFF)
        {
            /* Neither pass looks in the columns of the 70 original paragraphs for their lines:
             * only in those the 30 added take, and the one they begin in. */
            CHECK(work.stage[LITRYN_STAGE_PAGINATION].made <= 4);
        }
        if (reuse == LITRYN_PUBLICATION_REUSE_ON)
        {
            CHECK(work.stage[LITRYN_STAGE_GLYPH_GEOMETRY].copied > 0);
            CHECK(work.stage[LITRYN_STAGE_GLYPH_GEOMETRY].made < 140);
        }
        CHECK(equals_cold(s, &report));
    }
    /* Sixteen headings ahead of the body, kept together, fit no column: a keep between two of them
     * gives way, and the first composition's rate shows the pages as for any text. */
    const litryn_editor_source_change change = {body, body, headings, strlen(headings)};
    litryn_editor_command command = {.sequence = ++sequence,
                                     .revision = revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
          report.flow_speculation == 3 && report.flow_speculation_stops == 1);
    litryn_editor_problem problem;
    CHECK(litryn_editor_session_problems_from(s, 0, &problem, 1) == 1 && problem.code == 3091);
    CHECK(equals_cold(s, &report));
    litryn_editor_session_destroy(s);
    return true;
}

static bool flow_counts_tried_first(void)
{
    return flow_counts_with(LITRYN_PUBLICATION_REUSE_OFF) &&
           flow_counts_with(LITRYN_PUBLICATION_REUSE_ON) &&
           flow_counts_with(LITRYN_PUBLICATION_REUSE_VERIFY);
}

/* A line that no page of the text leaves room for beside an object goes on to pages made for it,
 * as much where an edit makes it so as where the document is opened so: past the page the object
 * stands on, and past a left page that its decoration covers. The counts tried first, those of
 * before the edit and those its placement shows, have no such page: the text is sized. */
static bool covered_line_goes_on(void)
{
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    native.retention_allocator = litryn_allocator_system();
    litryn_live_policy policy = session_policy();
    policy.native = &native;

    static const struct
    {
        const char *source, *before, *text; /* What the edit writes, before what. */
        size_t pages, then;                 /* Before it and after. */
    } cases[] = {
        {"\\paginate(text){\n"
         "\\rectangle(anchor: free, x: 0pt, y: 0pt, width: 216pt, height: 144pt)\nWords\n}\n",
         ")\nWords", ", wrap: jump-column", 1, 2},
        {"\\document(width: 3in, height: 2in, margin: 0in, binding: left)\n"
         "\\artwork(cover){\\rectangle(x: 0in, y: 0in, width: 3in, height: 2in)}\n"
         "\\paginate(text, decorations: (left: [\\cover(wrap: jump-column)])){\n"
         "One\n\nTwo\n}\n",
         "Two", "\\break\n\n", 1, 3},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy,
                                                      cases[i].source, strlen(cases[i].source),
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(prepared_pages(s, &report) == cases[i].pages);
        const size_t at = (size_t)(strstr(cases[i].source, cases[i].before) - cases[i].source);
        const litryn_editor_source_change change = {at, at, cases[i].text, strlen(cases[i].text)};
        litryn_editor_command command = {.sequence = 2,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        litryn_editor_problem problem;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        const size_t then = prepared_pages(s, &report);
        if (then != cases[i].then || report.flow_speculation != 2)
            fprintf(stderr, "covered line %zu: %zu pages, speculation %u\n", i, then,
                    report.flow_speculation);
        CHECK(then == cases[i].then && report.flow_speculation == 2 &&
              litryn_editor_session_problems_from(s, 0, &problem, 1) == 0 &&
              equals_cold(s, &report));
        command = (litryn_editor_command){
            .sequence = 3, .revision = receipt.update.revision, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && prepared_pages(s, &report) == cases[i].pages &&
              equals_cold(s, &report));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A column's first line stands by the height of its letters, which a line without text has of its
 * font: under a `leading` that stays, another font size moves it all the same, and what follows. */
static bool empty_first_line_follows_its_font(void)
{
    static const char *const tops[] = {
        "\\block(leading: 15pt){\n\n}\n\n", "One.\n\n\\break\n\n\\block(leading: 15pt){\n\n}\n\n",
        "\\block(leading: 15pt){\\list{\\item{}\n\\item{One.}}}\n\n"};

    static const struct
    {
        const char *from, *to;
    } edits[] = {{"12pt", "10pt"}, {"10pt", "14pt"}, {"Tinos", "Arimo"}};

    const litryn_live_native_policy saved = session_native;
    session_keeps();
    litryn_live_policy policy = session_policy();
    policy.native = &session_native;
    for (size_t i = 0; i < sizeof(tops) / sizeof(*tops); ++i)
    {
        char source[512];
        const int length = snprintf(source, sizeof(source),
                                    "\\style(basic, font-family: \"Tinos\", font-size: 12pt)\n"
                                    "\\document(style: basic)\n"
                                    "\\paginate(text, width: 4in, height: 3in, margin: 0.5in){\n"
                                    "%sOne line of text.\n}\n",
                                    tops[i]);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy,
                                                      source, (size_t)length, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        for (size_t e = 0; e <= sizeof(edits) / sizeof(*edits); ++e)
        {
            litryn_live_report report;
            CHECK((!e || edit_in(s, edits[e - 1].from, edits[e - 1].to, e)) &&
                  litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            if (!equals_cold(s, &report))
            {
                fprintf(stderr, "text %zu, edit %zu\n", i, e);
                return false;
            }
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    session_native = saved;
    return true;
}

/* Which decorations each page takes (LANGUAGE §7), as the published graph paints them: a list
 * sets every page and a record only the keys it names, merged over the inherited value; `first`
 * is where a paginate or a `break-before` starts a page, never a `\break` alone, which opens a
 * page that takes `left`, `right` or `rest`; a side break's blank page takes none. Each page's
 * decorations by artwork, pages apart, `-` for none. */
static bool decorations_by_page(void)
{
    /* A body's paragraphs: #R twelve of the river's sentences, #H twelve of the harbour's, #T
     * fourteen of the tide's. */
    static const struct
    {
        char mark;
        unsigned times;
        const char *sentence;
    } fills[] = {
        {'R', 12,
         "The river widens below the weir and the boats wait there for the tide to turn "
         "again. "},
        {'H', 12, "The harbour master posts the tides each morning on the board by the steps. "},
        {'T', 14, "The river widens below the weir and the boats wait there for the tide. "},
    };

#define INSERTED "\\page{\\frame(x: 15mm, y: 20mm, width: 60mm, height: 10mm){Inserted page}}\n"

    enum
    {
        CHAPTERS,
        INSERTED_BEFORE,
        INSERTED_WITHIN,
        BREAKS
    };

    static const char *const bodies[] = {
        "\\heading{One}\n#R\n\n#R\n\\heading{Two}\n#H\n\n#H\n",
        "\\heading{One}\n#R\n\n#R\n" INSERTED "\\heading{Two}\n#H\n\n#H\n",
        "\\heading{One}\n#R\n" INSERTED "\n#R\n\\heading{Two}\n#H\n\n#H\n",
        /* One body, written on two lines. */
        ("#T\n\n#T\n\\page{\\frame(x: 15mm, y: 20mm, width: 60mm, height: 10mm){Inserted}}\n"
         "#T\n\n#T\n\\break(page)\n#T\n\\break(column)\n#T\n"),
    };
#undef INSERTED

    static const struct
    {
        const char *document, *opener, *paginate;
        unsigned body;
        const char *after, *expected;
    } cases[] = {
        /* A list on the document: every page. */
        {"decorations: [all]", "page", "", CHAPTERS, "", "all all all all all all"},
        {"", "page", ", decorations: (first: [first], rest: [rest])", CHAPTERS, "",
         "first rest rest first rest rest"},
        {"binding: left", "page",
         ", decorations: (first: [first], left: [left], right: [right], rest: [rest])", CHAPTERS,
         "", "first left right first right left"},
        {"binding: left", "page", ", decorations: (left: [left], rest: [rest])", CHAPTERS, "",
         "rest left rest left rest left"},
        /* The blank page a side break inserts takes none. */
        {"binding: left", "right", ", decorations: (first: [first], left: [left], right: [right])",
         CHAPTERS, "", "first left right - first left right"},
        /* A record merges by key: `first: []` clears the inherited first pages only. */
        {"binding: left, decorations: (left: [left], right: [right])", "page",
         ", decorations: (first: [])", CHAPTERS, "", "- left right - right left"},
        {"decorations: [all]", "page", ", decorations: (first: [first])", CHAPTERS, "",
         "first all all first all all"},
        /* A designed page takes `left`, `right` and `rest`, never an inherited `first`. */
        {"binding: left, decorations: (first: [first], left: [left], right: [right], rest: [rest])",
         "page", "", CHAPTERS,
         "\\page{\\frame(x: 15mm, y: 20mm, width: 60mm, height: 10mm){A designed page}}\n",
         "first left right first right left right"},
        /* A nearer list replaces every key of an inherited record. */
        {"decorations: (rest: [rest])", "page", ", decorations: [all]", CHAPTERS, "",
         "all all all all all all"},
        {"decorations: (rest: [rest])", "page", ", decorations: []", CHAPTERS, "", "- - - - - -"},
        /* A page written in the text takes its side's; the heading after it opens a first page. */
        {"binding: left", "page",
         ", decorations: (first: [first], left: [left], right: [right], rest: [rest])",
         INSERTED_BEFORE, "", "first left right left first left right"},
        {"binding: left", "page",
         ", decorations: (first: [first], left: [left], right: [right], rest: [rest])",
         INSERTED_WITHIN, "", "first left right left first left right"},
        /* `\break(page)` opens an ordinary page: page 7 is `rest`. */
        {"", "page", ", decorations: (first: [first], rest: [rest])", BREAKS, "",
         "first rest rest rest rest rest rest rest rest rest"},
    };

    bool passed = true;
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        static char body[16384], source[20000];
        size_t at = 0;
        for (const char *c = bodies[cases[k].body]; *c && at < sizeof(body); ++c)
        {
            if (*c != '#')
            {
                body[at++] = *c;
                continue;
            }
            ++c;
            size_t f = 0;
            while (f < sizeof(fills) / sizeof(fills[0]) && fills[f].mark != *c)
            {
                ++f;
            }
            CHECK(f < sizeof(fills) / sizeof(fills[0]));
            for (unsigned n = fills[f].times; n && at < sizeof(body); --n)
            {
                at += (size_t)snprintf(body + at, sizeof(body) - at, "%s", fills[f].sentence);
            }
        }
        CHECK(at < sizeof(body));
        body[at] = 0;
        static const char *const keys[][2] = {{"all", "ALL"},
                                              {"first", "FIRST"},
                                              {"left", "LEFT"},
                                              {"right", "RIGHT"},
                                              {"rest", "REST"}};
        int length = snprintf(source, sizeof(source), "\\document(size: a6, margin: 15mm%s%s)\n",
                              cases[k].document[0] ? ", " : "", cases[k].document);
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && length > 0; ++i)
        {
            length += snprintf(source + length, sizeof(source) - (size_t)length,
                               "\\artwork(%s){\\frame(x: 10mm, y: 140mm, width: 80mm, height: "
                               "6mm){%s \\page-number}}\n",
                               keys[i][0], keys[i][1]);
        }
        length += snprintf(source + length, sizeof(source) - (size_t)length,
                           "\\style(chapter, for: \\heading(level: 1), break-before: %s)\n"
                           "\\paginate(book%s){\n%s}\n%s",
                           cases[k].opener, cases[k].paginate, body, cases[k].after);
        CHECK(length > 0 && (size_t)length < sizeof(source));
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2010, &policy,
                                                      source, (size_t)length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(
                  session, litryn_editor_session_state(session).revision, &graph) == LITRYN_OK &&
              graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        char pages[256] = {0};
        size_t used = 0;
        for (size_t page = 0; page < view.page_count && used < sizeof(pages); ++page)
        {
            used += (size_t)snprintf(pages + used, sizeof(pages) - used, "%s", page ? " " : "");
            const size_t named = used;
            for (size_t i = 0; i < litryn_publishing_page_at(view.order, page).layer_count &&
                               used < sizeof(pages);
                 ++i)
            {
                const litryn_publishing_layer local = litryn_publishing_layer_at(&view, page, i);
                const litryn_publishing_layer *l = &local;
                if (l->kind == LITRYN_PUBLISHING_LAYER_INSTANCE && !view.placements[l->object].use)
                {
                    used += (size_t)snprintf(pages + used, sizeof(pages) - used, "%s%s",
                                             used > named ? "," : "",
                                             view.placements[l->object].artwork_id);
                }
            }
            if (used == named && used < sizeof(pages))
            {
                used += (size_t)snprintf(pages + used, sizeof(pages) - used, "-");
            }
        }
        litryn_publishing_report_destroy(&graph);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        if (strcmp(pages, cases[k].expected))
        {
            fprintf(stderr, "case %zu: pages take [%s], expected [%s]\n", k, pages,
                    cases[k].expected);
            passed = false;
        }
    }
    return passed;
}

/* The graph of the session's current revision and how many pages it has. */
static bool graph_pages(litryn_editor_session *session, litryn_publishing_report *graph,
                        size_t *pages)
{
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(session, litryn_editor_session_state(session).revision,
                                           graph) == LITRYN_OK &&
          graph->outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(graph->result, &view) == LITRYN_OK);
    *pages = view.page_count;
    return true;
}

/* Every question and every edit of a revision reads the graph its publication was composed on
 * (litryn_live_publishing), with the pages shown: one and the same. An edit's revision has
 * another, made for the first question before its pages are drawn and with as few of them as its
 * text may have, until its own publication's. A graph taken before an edit is read as it was for as
 * long as it is held. */
static bool graph_is_the_publications(void)
{
    static const char opens[] = "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n"
                                "\\document(style: basic)\n"
                                "\\paginate(tides,width:3in,height:2in,margin:0.5in){";
    char source[4096];
    size_t length = (size_t)snprintf(source, sizeof(source), "%s", opens);
    for (unsigned n = 0; n < 12; ++n)
    {
        length += (size_t)snprintf(source + length, sizeof(source) - length,
                                   "High water comes to the village.\n\n");
    }
    length += (size_t)snprintf(source + length, sizeof(source) - length, "}\n");
    CHECK(length < sizeof(source));
    const litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 4177, &policy,
                                                  source, length, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(ready(session));
    litryn_publishing_report first = {0}, again = {0}, edited = {0}, drawn = {0};
    size_t pages = 0, same = 0, fewest = 0, now = 0;
    CHECK(graph_pages(session, &first, &pages) && graph_pages(session, &again, &same));
    CHECK(pages > 1 && first.result == again.result);
    litryn_publishing_report_destroy(&again);
    litryn_publishing_view view;
    char story[64];
    CHECK(litryn_publishing_get(first.result, &view) == LITRYN_OK &&
          view.written_story_count == 1 &&
          snprintf(story, sizeof(story), "%s", view.stories[0].id) < (int)sizeof(story));
    const litryn_editor_source_change change = {strlen(opens), strlen(opens), "The ", 4};
    const litryn_editor_command typed = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &typed, &receipt) == LITRYN_OK &&
          receipt.update.committed);
    CHECK(graph_pages(session, &edited, &fewest) && graph_pages(session, &again, &same));
    CHECK(edited.result != first.result && again.result == edited.result && fewest == 1);
    litryn_publishing_report_destroy(&again);
    CHECK(ready(session) && graph_pages(session, &drawn, &now));
    CHECK(drawn.result != edited.result && now == pages);
    /* The first one, two revisions later. */
    CHECK(litryn_publishing_get(first.result, &view) == LITRYN_OK && view.page_count == pages &&
          view.written_story_count == 1 && !strcmp(view.stories[0].id, story));
    litryn_publishing_report_destroy(&first);
    litryn_publishing_report_destroy(&edited);
    litryn_publishing_report_destroy(&drawn);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* A host that fetches hyphenation packs asks for the languages before each composition
 * (litryn_editor_session_languages). The graph made to answer is the one that composition begins
 * with: all that is done is what is done without the question, whatever was edited, and what is
 * composed is what a session opened there composes. */
static bool languages_before_composing(void)
{
    static const struct
    {
        const char *from, *to;
    } edits[] = {{"tide 3", "tides 3"},
                 {"tide 5", "\\format(language: da){tide} 5"},
                 {"{tide}", "{tides}"},
                 {" 6 comes", " 6\n\ncomes"},
                 {"High tide 8", "\\break\n\nHigh tide 8"},
                 {"\\break\n\n", ""},
                 {"}\n", "}\n\\paginate(more){More.}\n"},
                 {"language: da", "language: [da]"}};

    enum
    {
        EDITS = sizeof(edits) / sizeof(*edits),
        ASKS = 1
    };

    char source[2048];
    size_t length = (size_t)snprintf(source, sizeof(source),
                                     "\\paginate(tides, width: 3in, height: 2in, margin: 0.5in){");
    for (unsigned n = 0; n < 12; ++n)
    {
        length += (size_t)snprintf(source + length, sizeof(source) - length,
                                   "High tide %u comes to the village.\n\n", n);
    }
    length += (size_t)snprintf(source + length, sizeof(source) - length, "}\n");
    CHECK(length < sizeof(source));
    const litryn_live_native_policy saved = session_native;
    session_keeps();
    test_allocator_state memory = {0};
    litryn_editor_session *s[2];
    litryn_live_native_policy native[2] = {session_native, session_native};
    litryn_stage_work work[2];
    litryn_vector tags;
    CHECK(litryn_vector_init(&tags, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
    for (size_t e = 0; e <= EDITS; ++e)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            native[k].work = &work[k];
            litryn_live_policy policy = session_policy();
            policy.native = &native[k];
            CHECK(e ? edit_in(s[k], edits[e - 1].from, edits[e - 1].to, e)
                    : litryn_editor_session_create_with_files(test_allocator_make(&memory), 8,
                                                              &policy, source, length, NULL, 0,
                                                              NULL, &s[k]) == LITRYN_OK);
            work[k] = (litryn_stage_work){0};
            CHECK(k != ASKS || litryn_editor_session_languages(s[k], &tags) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(s[k], &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(k != ASKS || !report.text_items_made);
            /* Both: a comparison asks for the problems, which is work of the session's. */
            CHECK(equals_cold(s[k], &report));
        }
        if (!work[ASKS].stage[LITRYN_STAGE_GRAPH].made || memcmp(&work[0], &work[1], sizeof(*work)))
        {
            fprintf(stderr, "edit %zu: %zu of the graph made, %zu where the languages are asked\n",
                    e, work[0].stage[LITRYN_STAGE_GRAPH].made,
                    work[ASKS].stage[LITRYN_STAGE_GRAPH].made);
            return false;
        }
    }
    litryn_vector_destroy(&tags);
    litryn_editor_session_destroy(s[0]);
    litryn_editor_session_destroy(s[1]);
    session_native = saved;
    CHECK(!memory.live_count);
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(selected_story_journal());
    return passed;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(style_limit_beside_composer());
    SESSION_CASE(literal_visual_edits());
    SESSION_CASE(flow_counts_tried_first());
    SESSION_CASE(covered_line_goes_on());
    SESSION_CASE(empty_first_line_follows_its_font());
    SESSION_CASE(fit_plan_binding());
    SESSION_CASE(fit_gives_room());
    SESSION_CASE(fit_allocation_failures());
    SESSION_CASE(fit_pages_after_typing());
    SESSION_CASE(continuation_journal());
    SESSION_CASE(whitespace_enter_journal());
    SESSION_CASE(typed_space_relocation());
    SESSION_CASE(publication_journal());
    SESSION_CASE(publication_blocked_proof());
    SESSION_CASE(preflight_blocks_problems());
    SESSION_CASE(preflight_blocks_every_finder());
    SESSION_CASE(publication_extraction());
    SESSION_CASE(publication_multiline());
    SESSION_CASE(named_selection_journal(false));
    SESSION_CASE(named_selection_journal(true));
    SESSION_CASE(page_number_typing());
    SESSION_CASE(header_typing());
    SESSION_CASE(margin_typed());
    SESSION_CASE(deleted_page_object_repaints());
    SESSION_CASE(inspection_parts_typing());
    SESSION_CASE(contexts_named_from_a_later_unit());
    SESSION_CASE(decorations_by_page());
    SESSION_CASE(packet_units_are_made_as_read());
    SESSION_CASE(graph_is_the_publications());
    SESSION_CASE(languages_before_composing());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--sections-allocation-failures"))
    {
        const bool passed = sections_paint_allocation_failures();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--inspection-parts"))
    {
        const bool passed = inspection_parts_typing();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, publication_cases, &fonts);
}
