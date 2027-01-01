/* Figures and objects in text: anchored and edge objects, figures, shapes, artwork uses, fields. */
#include "test_editor_session.h"

/* A figure's caption is typed into in either order; Undo restores the exact bytes. */
static bool figure_caption_typing(void)
{
#define DOT \
    "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:1,g:2,b:3))}\n"

    static const struct
    {
        const char *source, *typed;
    } cases[] = {
        {DOT "\\paginate(s){\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{ab}}}\n",
         DOT "\\paginate(s){\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{aXb}}}\n"},
        {DOT "\\paginate(s){\\figure{\\caption{ab}\n\\group(width:1in,height:1in){\\dot}}}\n",
         DOT "\\paginate(s){\\figure{\\caption{aXb}\n\\group(width:1in,height:1in){\\dot}}}\n"},
        {"\\paginate(s){\\figure{\n\\caption{ab}\n}}\n",
         "\\paginate(s){\\figure{\n\\caption{aXb}\n}}\n"},
        /* A picture written directly: an artwork's use, before and after its caption. */
        {DOT "\\paginate(s){\\figure{\\dot(alt:\"d\")\n\\caption{ab}}}\n",
         DOT "\\paginate(s){\\figure{\\dot(alt:\"d\")\n\\caption{aXb}}}\n"},
        {DOT "\\paginate(s){\\figure{\\caption{ab}\n\\dot}}\n",
         DOT "\\paginate(s){\\figure{\\caption{aXb}\n\\dot}}\n"},
    };

#undef DOT
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(
                  test_allocator_make(&memory), 1940 + i, &policy, cases[i].source,
                  strlen(cases[i].source), NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Published "Figure 1. ab": the generated prefix takes no caret; b is logical 11. */
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 11, &caret));
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "X",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, cases[i].typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_command undo = {.sequence = 2,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, cases[i].source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a figure's caption is typed into above or below its picture, and undone");
    return true;
}

/* Each caret stop's x and line, in order, as `source` publishes them; false when it does not
 * compose or holds more stops than `room`. */
static bool published_stops(const char *source, litryn_i64 *x, size_t *line, size_t room,
                            size_t *count)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1960, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    *count = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) == LITRYN_OK)
        {
            CHECK(*count < room);
            x[*count] = stop.x;
            line[*count] = stop.line;
            ++*count;
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* Whether two sources publish every caret stop at the same place. */
static bool same_stops(const char *a, const char *b, bool *same)
{
    litryn_i64 xa[512], xb[512];
    size_t la[512], lb[512], na = 0, nb = 0;
    CHECK(published_stops(a, xa, la, 512, &na) && published_stops(b, xb, lb, 512, &nb));
    *same = na == nb && na;
    for (size_t i = 0; *same && i < na; ++i)
    {
        *same = xa[i] == xb[i] && la[i] == lb[i];
    }
    return true;
}

/* A caption of one line sits where its figure or table does (LANGUAGE §8): under a figure
 * aligned start, centred (the default) or end, spanning columns, or above a table, it is placed
 * as the same caption written with that `align`; a caption of two lines is an ordinary paragraph
 * of its style; an `align` on the caption or in a `for: \caption` style places it instead. Each
 * equality has its control: the rule's placement differs from the paragraph's own. */
static bool captions_follow_their_figures(void)
{
#define CAP_HEAD "\\paginate(s,width:4in,height:4in,margin:0.5in%s){"
#define CAP_FIGURE "\\figure%s{\\rectangle(width:1in,height:1in)\n\\caption%s{%s}}\n\nAfter.}\n"
#define LONG_CAPTION \
    "A caption long enough to need a second line in this column, so it is set as a paragraph."

    static const struct
    {
        const char *columns, *figure, *text, *rule, *same, *other, *style;
    } cases[] = {
        {"", "", "Dusk.", "", "(align:center)", "(align:start)", ""},
        {"", "(align:start)", "Dusk.", "", "(align:start)", "(align:center)", ""},
        {"", "(align:center)", "Dusk.", "", "(align:center)", "(align:start)", ""},
        {"", "(align:end)", "Dusk.", "", "(align:end)", "(align:start)", ""},
        /* Spanning both columns: centred in both. */
        {",columns:2", "(span:all)", "Dusk.", "", "(align:center)", "(align:start)", ""},
        /* Two lines: the paragraph's own placement, the start. */
        {"", "", LONG_CAPTION, "", "(align:start)", "(align:center)", ""},
        /* Its own `align` and a `for: \caption` style's place it, one line or not. */
        {"", "(align:start)", "Dusk.", "(align:end)", "(align:end)", "(align:start)", ""},
        {"", "(align:start)", "Dusk.", "", "(align:end)", "(align:start)",
         "\\style(for:\\caption,align:end)\n"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char rule[1024], same[1024], other[1024];
        char head[128];
        snprintf(head, sizeof(head), CAP_HEAD, cases[i].columns);
        snprintf(rule, sizeof(rule), "%s%s" CAP_FIGURE, cases[i].style, head, cases[i].figure,
                 cases[i].rule, cases[i].text);
        snprintf(same, sizeof(same), "%s" CAP_FIGURE, head, cases[i].figure, cases[i].same,
                 cases[i].text);
        snprintf(other, sizeof(other), "%s" CAP_FIGURE, head, cases[i].figure, cases[i].other,
                 cases[i].text);
        bool equal = false, different = true;
        CHECK(same_stops(rule, same, &equal) && same_stops(rule, other, &different));
        if (!equal || different)
        {
            printf("caption case %zu: %s\n", i, rule);
        }
        CHECK(equal && !different);
    }
    /* A table's caption above it, by the table's `align`. */
    static const char *const tables[3] = {
        "\\paginate(s,width:4in,height:4in,margin:0.5in){"
        "\\table(align:end,column-widths:[1in,1in]){\\caption{Tides.}\n\\row{a | b}}\n\nAfter.}\n",
        "\\paginate(s,width:4in,height:4in,margin:0.5in){"
        "\\table(align:end,column-widths:[1in,1in]){\\caption(align:end){Tides.}\n\\row{a | b}}"
        "\n\nAfter.}\n",
        "\\paginate(s,width:4in,height:4in,margin:0.5in){"
        "\\table(align:end,column-widths:[1in,1in]){\\caption(align:start){Tides.}\n\\row{a | b}}"
        "\n\nAfter.}\n"};
    bool equal = false, different = true;
    CHECK(same_stops(tables[0], tables[1], &equal) && same_stops(tables[0], tables[2], &different));
    CHECK(equal && !different);
#undef CAP_HEAD
#undef CAP_FIGURE
#undef LONG_CAPTION
    puts("PASS a one-line caption sits as its figure or table does; a longer one, or one aligned "
         "by itself or its style, as its paragraph");
    return true;
}

/* Anchored objects (LANGUAGE §5): a sized group written in text, anchored above and aligned,
 * stands on its own lines and moves with its text. Typing before it, enough to push it onto the
 * next page and back, equals a cold compile each time; its line has no caret; Backspace at the
 * paragraph after it selects it, a second key takes it whole, and deletion in that paragraph works.
 */
static bool anchored_objects_follow_edits(void)
{
#define AO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n" \
    "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define AO_TAIL \
    "\n\n\\group(width:1in,height:1in,alt:\"x\",anchor:above,align:center){\\mark}\n\nAfter " \
    "it.}\n"
    static const char source[] = AO_HEAD "Lead.\n\nOne.\n\nTwo.\n\nThree.\n\nFour." AO_TAIL;
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1977, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* Lines typed at the start push the object over a page's end, and deleting them brings it
     * back: each state is cold's. */
    for (size_t k = 0; k < 6; ++k)
    {
        litryn_live_edit_target caret;
        CHECK(caret_at(session, 0, &caret));
        litryn_editor_command c = {.sequence = 1 + k,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    }
    for (size_t k = 0; k < 6; ++k)
    {
        litryn_editor_command undo = {.sequence = 20 + k,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    }
    CHECK(bytes_are(session, source));
    /* "Lead." 0-4, "One." 5-8, "Two." 9-12, "Three." 13-18, "Four." 19-23, "After it." 24 on:
     * the object's line takes no logical byte and no stop. */
    bool committed;
    /* The first Backspace selects the group without touching the source. Only a
     * second key on that selection takes it with the gap. */
    litryn_live_edit_target caret;
    CHECK(caret_at(session, 24, &caret));
    litryn_editor_command key = {.sequence = 39,
                                 .revision = caret.revision,
                                 .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                 .target = caret,
                                 .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    litryn_editor_receipt chosen, taken;
    CHECK(litryn_editor_session_execute(session, &key, &chosen) == LITRYN_OK);
    CHECK(chosen.status == LITRYN_OK && chosen.has_selection && !chosen.update.committed &&
          !chosen.reveal.epoch && bytes_are(session, source));
    CHECK(chosen.selection_from == (size_t)(strstr(source, "\\group") - source) &&
          chosen.selection_to == (size_t)(strstr(source, "\n\nAfter") - source));
    /* With no text stops on the group's line the page chooses the sole object
     * listed for s in this publication. */
    key = (litryn_editor_command){.sequence = 40,
                                  .revision = caret.revision,
                                  .kind = LITRYN_EDITOR_TEXT_OBJECT_DELETE,
                                  .target = {.publication = caret.publication},
                                  .from = 0,
                                  .text = (const unsigned char *)"s",
                                  .length = 1,
                                  .taking = true};
    CHECK(litryn_editor_session_execute(session, &key, &taken) == LITRYN_OK &&
          taken.status == LITRYN_OK && taken.update.committed &&
          bytes_are(session, AO_HEAD "Lead.\n\nOne.\n\nTwo.\n\nThree.\n\nFour.\n\nAfter it.}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    CHECK(undo_step(session, 41, false, &report) && bytes_are(session, source));
    CHECK(range_edit(session, 25, false, 26, true, "", false, 42, &committed) && committed);
    CHECK(bytes_are(session, AO_HEAD "Lead.\n\nOne.\n\nTwo.\n\nThree.\n\nFour."
                                     "\n\n\\group(width:1in,height:1in,alt:\"x\",anchor:above,"
                                     "align:center){\\mark}\n\nAter it.}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef AO_HEAD
#undef AO_TAIL
    puts("PASS anchored objects follow their text, equal to cold; no caret on them, Backspace "
         "selects the group and the next key takes it whole");
    return true;
}

/* Facts of the session's current publication against a cold session of the same bytes holding
 * one supplied file. */
static bool equals_cold_with(litryn_editor_session *s, const litryn_live_report *warm_report,
                             const char *path, const char *bytes)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, path, bytes, strlen(bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_vector warm = {0}, expected = {0};
    CHECK(litryn_editor_session_facts(s, warm_report->revision, warm_report->publication,
                                      16 * 1024 * 1024, &warm) == LITRYN_OK);
    CHECK(litryn_editor_session_facts(cold, report.revision, report.publication, 16 * 1024 * 1024,
                                      &expected) == LITRYN_OK);
    const bool same =
        warm.length == expected.length && !memcmp(warm.data, expected.data, expected.length);
    if (!same)
    {
        fprintf(stderr, "facts differ from cold: %zu vs %zu\n", warm.length, expected.length);
    }
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    CHECK(same);
    return true;
}

/* Natural sizes (LANGUAGE §5) come from outside the text that holds them: an artwork's from
 * its declaration's bounds, an image's from its file, and a share's from its column. A Source edit
 * of the artwork's geometry, outside the story, one of a share or of the paper, and other bytes
 * supplied under the image's path each recompose the objects at their new sizes, equal to a cold
 * session, as a session's default and with the worker's plan, section and page reuse, verified. */
static bool sizes_follow_their_sources(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead \\group(alt:\"m\"){\\mark} on "
        "the line.\n\n\\group(alt:\"n\",anchor:above){\\mark}\n\nA picture "
        "\\image(\"images/pic.svg\",height:0.25in) in its line.\n\n\\image(\"images/pic.svg\","
        "anchor:above)\n\n\\figure(f){\\group(alt:\"p\"){\\image(\"images/pic.svg\")}}\n\nOne "
        "\\image(\"images/pic.svg\",width:50%) half as wide as its column.\n\nLast.}\n";
    static const char narrow[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96\" height=\"48\">"
        "<rect width=\"96\" height=\"48\" fill=\"#204060\"/></svg>";
    static const char wide[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"240\" height=\"72\">"
        "<rect width=\"240\" height=\"72\" fill=\"#604020\"/></svg>";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1981, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", narrow,
                                                   strlen(narrow)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        /* The artwork grows and shrinks: both groups showing it follow. A share is another one, a
         * length and a share again, and its column as wide as other paper has it. */
        static const char *const steps[][2] = {
            {"width:1in,height:0.5in", "width:2.5in,height:1.5in"},
            {"width:2.5in,height:1.5in", "x:0.5in,width:0.25in,height:0.25in"},
            {"x:0.5in,width:0.25in,height:0.25in", "width:1in,height:0.5in"},
            {"width:50%", "width:40%"},
            {"width:40%", "width:1.25in"},
            {"width:1.25in", "width:30%"},
            {"width:4in,height:4in", "width:5in,height:4in"}};
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = 10 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        }
        /* Other bytes under the same path: every image showing it takes their size. */
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", wide, strlen(wide)) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", wide));
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", narrow,
                                                   strlen(narrow)) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        litryn_editor_session_destroy(session);
    }
    puts("PASS sizes follow their artwork's declaration, their file and their column, equal to "
         "cold");
    return true;
}

/* Any number of wraps on a column (LANGUAGE "Limits"): 100 rectangles wrapping their bounds and
 * 70 their outlines, past the 64 once fixed, compose cold and after an edit equal to cold, with
 * and without the worker's reuse. */
static bool many_wraps_compose(void)
{
    static char source[32768];
    size_t at = (size_t)snprintf(source, sizeof(source),
                                 "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                                 "width:3in,height:3in)\n");
    for (int i = 0; i < 100; ++i)
    {
        at += (size_t)snprintf(source + at, sizeof(source) - at,
                               "\\rectangle(x:0.5in,y:%d.%03din,width:0.1in,height:0.02in,"
                               "fill:black,wrap:bounds,wrap-side:right)\n",
                               (500 + 25 * i) / 1000, (500 + 25 * i) % 1000);
    }
    for (int i = 0; i < 70; ++i)
    {
        at += (size_t)snprintf(source + at, sizeof(source) - at,
                               "\\rectangle(x:3.3in,y:%d.%03din,width:0.1in,height:0.02in,"
                               "fill:black,wrap:outline,wrap-side:left)\n",
                               (500 + 35 * i) / 1000, (500 + 35 * i) % 1000);
    }
    at += (size_t)snprintf(source + at, sizeof(source) - at,
                           "}\n\\story(s,through:[a]){Lorem ipsum dolor sit amet, consectetur "
                           "adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore "
                           "magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation.}\n");
    CHECK(at < sizeof(source));
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1984, &policy,
                                                      source, at, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(session, &report));
        CHECK(picture_source_edit(session, "\\rectangle(x:0.5in,y:0.500in,width:0.1in",
                                  "\\rectangle(x:0.5in,y:0.500in,width:0.6in", 10, &report));
        CHECK(equals_cold(session, &report));
        CHECK(picture_source_edit(session, "\\rectangle(x:3.3in,y:0.500in,width:0.1in",
                                  "\\rectangle(x:2.9in,y:0.500in,width:0.5in", 11, &report));
        CHECK(equals_cold(session, &report));
        litryn_editor_session_destroy(session);
    }
    puts("PASS a column with 170 wraps, bounds and outlines, composes cold and after edits equal "
         "to cold");
    return true;
}

/* Wrap options through object styles (LANGUAGE §6): a rectangle's and an artwork use's named
 * style, a group's `for:` style; each Source edit of a style's wrap (its kind, a gap, a gap left
 * with no wrap, the object's own `wrap: none` over it, the style removed, the use's style removed
 * and restored) composes equal to cold, as the session's default and with the worker's plans,
 * sections and pages reused and verified. */
static bool styled_wraps_follow_their_styles(void)
{
    static const char source[] =
        "\\style(w,wrap:bounds)\n\\style(for:\\group,wrap:jump)\n"
        "\\artwork(post){\\rectangle(width:0.2in,height:0.6in,fill:black)}\n"
        "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:0.5in,fill:black,style:w)\n"
        "\\group(x:1.5in,y:2.5in){\\rectangle(width:0.5in,height:0.25in,fill:black)}\n"
        "\\post(x:2.6in,y:1.7in,style:w)}\n"
        "\\story(s,through:[a]){Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do "
        "eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, "
        "quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis "
        "aute irure dolor in reprehenderit in voluptate velit esse cillum dolore.}\n";
    static const char *const steps[][2] = {
        {"style(w,wrap:bounds)", "style(w,wrap:bounds,wrap-gap:9pt,wrap-side:left)"},
        {"style(for:\\group,wrap:jump)", "style(for:\\group,wrap:bounds,wrap-gap:4pt)"},
        {"style(w,wrap:bounds,", "style(w,"},
        {"fill:black,style:w", "fill:black,wrap:none,style:w"},
        {"wrap-side:left)", "wrap-side:left,wrap:jump-column)"},
        {"fill:black,wrap:none,style:w", "fill:black"},
        {"style(for:\\group,wrap:bounds,wrap-gap:4pt)", "style(for:\\group,wrap:jump)"},
        {"post(x:2.6in,y:1.7in,style:w)", "post(x:2.6in,y:1.7in)"},
        {"post(x:2.6in,y:1.7in)", "post(x:2.6in,y:1.7in,style:w)"}};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1983, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(session, &report));
        for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
        {
            if (!picture_source_edit(session, steps[k][0], steps[k][1], 10 + k, &report) ||
                !equals_cold(session, &report))
            {
                fprintf(stderr, "styled wrap step %zu, mode %d\n", k, mode);
                CHECK(false);
            }
        }

        CHECK(picture_source_edit(session, "wrap-gap:9pt,wrap-side:left,wrap:jump-column)",
                                  "wrap:bounds,wrap-gap:9pt,wrap-side:left)", 30, &report) &&
              equals_cold(session, &report));
        CHECK(picture_source_edit(session, "height:0.5in,fill:black)",
                                  "height:0.5in,fill:black,style:w)", 31, &report) &&
              equals_cold(session, &report));

        /* The square's (node #2) wrap set over what its style gives it (bounds, 9pt, left): the
         * default is then written, where without the style it takes the option out; one edge opens
         * the record of the four, and four alike are one length again. */
        static const struct
        {
            litryn_publishing_tree_field field;
            unsigned edge;
            const char *value, *expected;
        } fields[] = {
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP, 0, "4pt", "style:w,wrap-gap:4pt)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE, 0, "both",
             "style:w,wrap-gap:4pt,wrap-side:both)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP, 4, "1mm",
             "style:w,wrap-gap:(top:4pt,right:4pt,bottom:4pt,left:1mm),wrap-side:both)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP, 4, "4pt",
             "style:w,wrap-gap:4pt,wrap-side:both)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP, 0, "0pt",
             "style:w,wrap-gap:0pt,wrap-side:both)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP, 0, "none", "style:w,wrap:none)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP, 0, "jump", "style:w,wrap:jump)"},
            {LITRYN_PUBLISHING_TREE_FIELD_WRAP, 0, "none", "style:w,wrap:none)"},
        };

        for (size_t k = 0; k < sizeof(fields) / sizeof(*fields); ++k)
        {
            const char *const square = "#2";
            litryn_publishing_tree_request set = {.action = LITRYN_PUBLISHING_TREE_SET,
                                                  .ids = &square,
                                                  .count = 1,
                                                  .field = fields[k].field,
                                                  .specified = fields[k].edge,
                                                  .name = fields[k].value};
            litryn_editor_command c = {.sequence = 40 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_PAGE_TREE,
                                       .tree = &set};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (receipt.status != LITRYN_OK || !receipt.update.committed ||
                !strstr(bytes, fields[k].expected) ||
                litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
                report.phase != LITRYN_LIVE_READY || !equals_cold(session, &report))
            {
                fprintf(stderr, "styled wrap field %zu, mode %d (%d %d): %.*s\n", k, mode,
                        (int)receipt.status, (int)receipt.update.committed, (int)length, bytes);
                CHECK(false);
            }
        }
        litryn_editor_session_destroy(session);
    }
    puts("PASS wrap options through object styles follow their styles' edits, equal to cold, "
         "plain and with plan, section and page reuse verified");
    return true;
}

/* The same refusal as a cold session of the same bytes and file (none when `path` is NULL): its
 * phase, status and place; or, where the problem stands in (LANGUAGE "Problems and their
 * stand-ins"), the same problems listed, each with its code and place. */
static bool refusal_equals_cold(litryn_editor_session *s, const litryn_live_report *warm,
                                const char *path, const char *bytes)
{
    size_t length = 0;
    const unsigned char *source = litryn_editor_session_bytes(s, &length);
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 7, &policy,
                                                  (const char *)source, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(!path ||
          litryn_editor_session_library_supply(cold, path, bytes, strlen(bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK);
    bool same = report.phase == warm->phase && report.status == warm->status &&
                report.native_has_origin == warm->native_has_origin &&
                report.native_origin_start == warm->native_origin_start &&
                report.native_origin_length == warm->native_origin_length;
    bool listed = false;
    if (same && warm->phase == LITRYN_LIVE_READY && warm->status == LITRYN_OK)
    {
        litryn_editor_problem a[8], b[8];
        const size_t n = litryn_editor_session_problems_from(s, 0, a, 8);
        listed = n && n == litryn_editor_session_problems_from(cold, 0, b, 8);
        for (size_t i = 0; listed && i < n; ++i)
        {
            listed = a[i].code == b[i].code && a[i].from == b[i].from && a[i].to == b[i].to;
        }
    }
    litryn_editor_session_destroy(cold);
    CHECK(same && (listed || warm->phase != LITRYN_LIVE_READY || warm->status != LITRYN_OK));
    return true;
}

/* A figure's own `style:` (LANGUAGE §6): its counter options come before the `for: \\figure`
 * style's, through its `base:` chain, and a \\ref reads the label. Each Source edit (the style
 * written, its numbering changed, its base's numbering used, the option removed and written again)
 * composes equal to cold; a style no declaration names is refused as a cold session refuses it.
 * As the session's default and with the worker's plan, section and page reuse verified. */
static bool figure_styles_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\style(for:\\figure,numbering:\"Fig. {n}\")\n\\style(plate,numbering:\"Plate {n:I}\")\n"
        "\\style(look,base:plate)\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead \\ref(f) and \\ref(g).\n\n"
        "\\figure(f){\\mark(alt:\"m\")\n\\caption{A mark.}}\n\n"
        "\\figure(g){\\mark(alt:\"n\")\n\\caption{Another.}}\n\nLast.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;

    static const struct
    {
        const char *from, *to;
        bool composes;
    } steps[] = {
        {"\\figure(f)", "\\figure(f,style:plate)", true},
        {"\\style(plate,numbering:\"Plate {n:I}\")", "\\style(plate,numbering:\"Plate {n}\")",
         true},
        {"\\figure(f,style:plate)", "\\figure(f,style:look)", true},
        {"\\figure(g)", "\\figure(g,style:nosuch)", false},
        {"\\figure(g,style:nosuch)", "\\figure(g)", true},
        {"\\figure(f,style:look)", "\\figure(f)", true},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1987, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold(session, &report));
        for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
        {
            case_line = (int)k;
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k].from), steps[k].to,
                                                        strlen(steps[k].to)};
            litryn_editor_command edit = {.sequence = 40 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (steps[k].composes)
            {
                CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                CHECK(equals_cold(session, &report));
            }
            else
            {
                CHECK(refusal_equals_cold(session, &report, NULL, NULL));
            }
        }
        litryn_editor_session_destroy(session);
    }
    puts("PASS a figure's own style gives its numbering before its for: style, following Source "
         "edits, equal to cold");
    return true;
}

/* A figure's picture written directly (LANGUAGE §8): a use of an artwork and a bare image follow
 * their artwork's geometry, edited in Source, and other bytes supplied under the image's path, each
 * equal to a cold session; an edit of a use's `alt` and of a caption's place (first, then last)
 * changes only the tags, and each PDF is byte-identical to a cold one; the artwork's declaration
 * removed or renamed refuses the use as an unknown command, located as a cold session locates it,
 * and declared again composes equal to cold; as a session's default and with the worker's plan,
 * section and page reuse, verified. */
static bool figure_pictures_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead.\n\n"
        "\\figure(f){\\mark(alt:\"m\")\n\\caption{A mark.}}\n\n"
        "\\figure(g){\\caption{A picture.}\n\\image(\"images/pic.svg\",height:0.25in,alt:\"p\")}"
        "\n\nLast.}\n";
    static const char artwork[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead.\n\n"
        "\\figure(f){\\mark(alt:\"m\")\n\\caption{A mark.}}\n\nLast.}\n";
    static const char narrow[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96\" height=\"48\">"
        "<rect width=\"96\" height=\"48\" fill=\"#204060\"/></svg>";
    static const char wide[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"240\" height=\"72\">"
        "<rect width=\"240\" height=\"72\" fill=\"#604020\"/></svg>";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1983, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", narrow,
                                                   strlen(narrow)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        static const char *const steps[][2] = {
            {"width:1in,height:0.5in", "width:2.5in,height:1.5in"},
            {"width:2.5in,height:1.5in", "x:0.5in,width:0.25in,height:0.25in"},
            {"x:0.5in,width:0.25in,height:0.25in", "width:1in,height:0.5in"},
            {"height:0.25in,alt", "width:2in,alt"},
            {"\\mark(alt:\"m\")", "\\mark"}};
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            CHECK(picture_source_edit(session, steps[k][0], steps[k][1], 10 + k, &report));
            CHECK(equals_cold_with(session, &report, "images/pic.svg", narrow));
        }
        CHECK(litryn_editor_session_library_supply(session, "images/pic.svg", wide, strlen(wide)) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(equals_cold_with(session, &report, "images/pic.svg", wide));
        /* The artwork's declaration removed, renamed and restored: a use of no declared artwork is
         * an unknown command, refused as a cold session refuses it; declared again, it is the
         * figure's picture, equal to cold. */
        static const char *const declared[][2] = {
            {"\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n", ""},
            {"\\style(b,leading:15pt)\n",
             "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(width:1in,height:0.5in)}\n"},
            {"\\artwork(mark)", "\\artwork(spot)"},
            {"\\artwork(spot)", "\\artwork(mark)"}};
        for (size_t k = 0; k < sizeof(declared) / sizeof(declared[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, declared[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(declared[k][0]),
                                                        declared[k][1], strlen(declared[k][1])};
            litryn_editor_command edit = {.sequence = 30 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            if (k % 2)
            {
                CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                CHECK(equals_cold_with(session, &report, "images/pic.svg", wide));
            }
            else
            {
                CHECK(refusal_equals_cold(session, &report, "images/pic.svg", wide));
            }
        }
        litryn_editor_session_destroy(session);

        /* Tags alone: the use's alt and its caption's place, each PDF equal to a cold one. */
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1985, &policy,
                                                      artwork, sizeof(artwork) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(pdf_equals_cold(session, &report, &policy));
        static const char *const tags[][2] = {
            {"alt:\"m\"", "alt:\"A mark on the wall\""},
            {"\\mark(alt:\"A mark on the wall\")\n\\caption{A mark.}",
             "\\caption{A mark.}\n\\mark(alt:\"A mark on the wall\")"},
            {"(alt:\"A mark on the wall\")", ""}};
        for (size_t k = 0; k < sizeof(tags) / sizeof(tags[0]); ++k)
        {
            CHECK(picture_source_edit(session, tags[k][0], tags[k][1], 20 + k, &report));
            CHECK(pdf_equals_cold(session, &report, &policy));
        }
        litryn_editor_session_destroy(session);
    }
    puts("PASS figure pictures written directly follow their artwork, their file and their alt, "
         "equal to cold");
    return true;
}

static bool edge_objects_follow_edits(void)
{
#define EO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n" \
    "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define EO_TAIL \
    "\n\n\\figure(anchor:top){\\group(width:1in,height:1in,alt:\"x\"){\\mark}\n\\caption{A " \
    "caption.}}\n\nAfter it.\n\n\\table{\\row(min-height:0.5in){\\cell(vertical-align:bottom){a} " \
    "| b}}\n\n\\group(width:1in,height:0.5in,alt:\"y\",anchor:bottom){\\mark}\n\n" \
    "\\group(width:0.08in,height:0.15in,alt:\"z\",anchor:outside){\\mark}\n\nLast.}\n"
    static const char source[] = EO_HEAD "Lead.\n\nOne.\n\nTwo." EO_TAIL;
    /* As a session's default, and as the editor worker runs it, plans, sections and pages reused,
     * each reuse checked against a cold layout. */
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1979, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 8; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 1 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 8; ++k)
        {
            litryn_editor_command undo = {.sequence = 20 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        /* Its anchor changed in Source: bottom, above, top again; the other's to top. */
        CHECK(
            table_source_edit(session, "figure(anchor:top)", "figure(anchor:bottom)", 40, &report));
        CHECK(table_source_edit(session, "figure(anchor:bottom)", "figure(anchor:above)", 41,
                                &report));
        CHECK(
            table_source_edit(session, "figure(anchor:above)", "figure(anchor:top)", 42, &report));
        CHECK(table_source_edit(session, "anchor:bottom){", "anchor:top){", 43, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "anchor:top){\\mark}\n\n\\group(width:0.08in",
                                "anchor:bottom){\\mark}\n\n\\group(width:0.08in", 44, &report));
        /* Its caption and its height. */
        CHECK(table_source_edit(session, "A caption.",
                                "A longer caption, of a line or two at least.", 45, &report));
        CHECK(table_source_edit(session, "height:0.5in,", "height:0.75in,", 46, &report));
        /* Typing after both objects, and in the table beside them. */
        CHECK(table_source_edit(session, "Last.", "Last of all.", 47, &report));
        CHECK(table_source_edit(session, "{a}", "{a longer cell}", 48, &report));
        /* The margin note to the other margin, above and back. */
        CHECK(table_source_edit(session, "anchor:outside", "anchor:inside", 52, &report));
        CHECK(table_source_edit(session, "anchor:inside", "anchor:above", 53, &report));
        CHECK(
            table_source_edit(session, "\"z\",anchor:above", "\"z\",anchor:outside", 54, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef EO_HEAD
#undef EO_TAIL
    puts("PASS objects at a column's top and bottom follow their anchor lines and edits, equal to "
         "cold and to the complete search");
    return true;
}

/* An artwork's use written in text with an anchor (LANGUAGE §5 "Anchored objects") follows
 * paragraph breaks typed before it, Undo, and Source edits of its anchor (bottom, top, above, a
 * margin, in its line and back) and of its size, each equal to a cold compile and to the complete
 * search, as a session's default and with the worker's reuse verified. */
static bool anchored_uses_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\paginate(s,width:3in,height:3in,margin:0.25in){Lead.\n\nOne.\n\n"
        "\\mark(alt:\"y\",width:0.5in,anchor:bottom)\n\nTwo.\n\n"
        "\\mark(alt:\"z\",width:0.08in,anchor:outside)\n\nLast.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1979, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 1 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_editor_command undo = {.sequence = 20 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        CHECK(table_source_edit(session, "anchor:bottom", "anchor:top", 40, &report));
        CHECK(table_source_edit(session, "anchor:top", "anchor:above", 41, &report));
        CHECK(table_source_edit(session, "width:0.5in,anchor:above", "width:0.7in,anchor:above", 42,
                                &report));
        CHECK(table_source_edit(session, "\"z\",width:0.08in,anchor:outside",
                                "\"z\",width:0.08in,anchor:inside", 43, &report));
        CHECK(table_source_edit(session, "anchor:above", "anchor:inline", 44, &report));
        CHECK(table_source_edit(session, "anchor:inline", "anchor:bottom", 45, &report));
        CHECK(table_source_edit(session, "One.", "One, longer.", 46, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS an artwork's use anchored in text follows its anchor line and edits, equal to cold "
         "and to the complete search");
    return true;
}

/* Objects at a column's top or bottom and margin notes written in a list item and a paragraph
 * box (LANGUAGE "Where blocks stand") follow paragraph breaks typed before them, Undo, and Source
 * edits of their anchors and of the text around them, each equal to a cold compile and to the
 * complete search, as a session's default and with the worker's reuse verified. */
static bool edge_objects_in_items_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\style(boxed,fill:(r:230,g:230,b:250),inset:4pt)\n"
        "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\paginate(s,width:3in,height:3in,margin:0.25in){Lead.\n\n\\list(kind:numbered){"
        "\\item{\\group(width:1in,height:0.5in,alt:\"x\",anchor:top){\\mark}\n\nFirst.}\n"
        "\\item{Second.\n\n\\group(width:0.08in,height:0.15in,alt:\"z\",anchor:outside){\\mark}"
        "\n\nThird.}}\n\n\\block(boxed){Boxed.\n\n\\group(width:1in,height:0.4in,alt:\"y\","
        "anchor:bottom){\\mark}\n\nMore.}\n\nLast.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1981, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 1 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_editor_command undo = {.sequence = 20 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        /* The item's object to the foot, above its text and back; the box's to the top. */
        CHECK(table_source_edit(session, "\"x\",anchor:top", "\"x\",anchor:bottom", 40, &report));
        CHECK(table_source_edit(session, "\"x\",anchor:bottom", "\"x\",anchor:above", 41, &report));
        CHECK(table_source_edit(session, "\"x\",anchor:above", "\"x\",anchor:top", 42, &report));
        CHECK(table_source_edit(session, "\"y\",anchor:bottom", "\"y\",anchor:top", 43, &report));
        /* Text beside them, and the item's margin note to the other margin. */
        CHECK(table_source_edit(session, "First.", "First of all, a longer line.", 44, &report));
        CHECK(table_source_edit(session, "More.", "More text in the box.", 45, &report));
        CHECK(table_source_edit(session, "anchor:outside", "anchor:inside", 46, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS objects at a column's edge and margin notes in items and boxes follow edits, equal "
         "to cold and to the complete search");
    return true;
}

/* Spanning objects (LANGUAGE §5): a figure with its caption and an anchored group across a
 * paginate's columns follow paragraph breaks typed before them and Source edits of their span
 * (all, two, removed) and align, each equal to a cold compile and to the complete search, as a
 * session's default and with the worker's reuse verified. */
static bool spanning_objects_follow_edits(void)
{
    static const char source[] =
        "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\paginate(s,width:4in,height:3in,margin:0.25in,columns:3,gutter:0.1in){Lead.\n\nOne "
        "two three four five six seven.\n\n\\figure(span:all,align:center){\\group(width:1in,"
        "height:0.5in,alt:\"x\"){\\mark}\n\\caption{A caption.}}\n\nAfter it, more words to "
        "fill the columns below the figure.\n\n\\group(width:0.5in,height:0.3in,alt:\"y\","
        "anchor:above,span:2){\\mark}\n\nLast.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1983, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_live_edit_target caret;
            CHECK(caret_at(session, 0, &caret));
            litryn_editor_command c = {.sequence = 1 + k,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        for (size_t k = 0; k < 6; ++k)
        {
            litryn_editor_command undo = {.sequence = 20 + k,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        CHECK(table_source_edit(session, "span:all,align:center", "span:2,align:end", 40, &report));
        CHECK(table_source_edit(session, "span:2,align:end", "align:end", 41, &report));
        CHECK(table_source_edit(session, "anchor:above,span:2", "anchor:above,span:all", 42,
                                &report));
        CHECK(table_source_edit(session, "A caption.", "A longer caption across the columns.", 43,
                                &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS spanning objects follow their text and their span edits, equal to cold and to the "
         "complete search");
    return true;
}

/* A shape written in text or as a figure's picture (LANGUAGE §5, §8), drawn as an artwork
 * holding it alone: Backspace after it removes the whole shape, text is typed before it, and
 * Source edits of its size, of a colour it names, of a shape above its own lines, of a figure's
 * ellipse, of a union's part and a paragraph written before it, each then undone, equal a cold
 * session; as a session's default and with the worker's plan, section and page reuse, verified. */
/* A table's header and footer rows repeat after each break with the objects in their lines
 * (LANGUAGE §5, §8): edits to a header row's shape, its text, the footer's and the rows that
 * move the breaks settle as a cold session's, kept and verified or not, and each Undo restores the
 * source. */
static bool repeated_row_objects_editing(void)
{
    char source[4096];
    size_t n = (size_t)snprintf(
        source, sizeof(source),
        "\\let(rust:(r:180,g:80,b:40))\n\\paginate(s,width:7in,height:4in,margin:0.5in,columns:3){"
        "Lead.\n\n\\table(header-rows:1,footer-rows:1){\\row{Head "
        "\\rectangle(width:0.2in,height:0.2in,fill:rust) | Two}\n");
    for (size_t r = 0; r < 30; ++r)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n, "\\row{r%zu | v%zu}\n", r, r);
    }
    snprintf(source + n, sizeof(source) - n,
             "\\row{Foot \\ellipse(width:0.1in,height:0.1in,fill:rust) | z}}}\n");
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    static const char *const steps[][2] = {
        {"width:0.2in,height:0.2in", "width:0.3in,height:0.25in"}, /* The header's shape. */
        {"Head ", "Header "},                                      /* Text before it. */
        {"width:0.1in,height:0.1in", "width:0.15in,height:0.1in"}, /* The footer's. */
        {"\\row{r0 | v0}\n", "\\row{r0 | v0}\n\\row{x | y}\n\\row{x | y}\n\\row{x | y}\n"},
        {"Lead.", "Lead.\n\nA paragraph more."}, /* Moves every break. */
        {"g:80", "g:120"},                       /* A colour both shapes name. */
    };
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1992, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        size_t sequence = 1;
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                  equals_cold(session, &report));
        }
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                  equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
    }
    puts("PASS objects in a table's repeated header and footer rows follow edits as cold, kept "
         "and verified or not");
    return true;
}

/* An object's `x` and `y` nudge (LANGUAGE §5) moves its paint alone: one leaving its line's
 * box, written, changed, added and removed, and its neighbours' and another page's text edited, a
 * captioned figure's nudge changed and its caption's text grown to a second line, a table's nudge
 * changed and a cell's text typed, each and every Undo equal to cold, kept and verified or not. */
static bool nudged_object_editing(void)
{
    char source[4096];
    size_t n = (size_t)snprintf(
        source, sizeof(source),
        "\\let(rust:(r:180,g:80,b:40),shift:0.1in,lift:-0.05in)\n\\artwork(dot){\\ellipse(width:"
        "0.1in,height:0.1in,fill:rust)}\n\\paginate(s,width:4in,height:3in,margin:0.5in){"
        "Lead \\rectangle(y:-0.3in,width:0.2in,height:0.1in,fill:rust) tail and a \\dot here.\n\n"
        "Next line under it.\n\n\\group(anchor:above,x:0.5in,width:0.4in,height:0.2in){\\dot}\n\n"
        "\\figure(x:0.1in,y:-0.05in){\\dot\\caption{A caption that moves.}}\n\n"
        "\\table(x:-0.1in,y:0.05in,row-rule:(width:0.5pt,paint:rust)){\\row{Cell one | "
        "two}\n\\row{three | "
        "four}\n\\caption{The table moves.}}\n\n\\figure(y:lift){\\dot\\caption{Moved by a "
        "name.}}\n\n\\table(x:shift){\\row{Named | shift}}\n\n");
    for (size_t r = 0; r < 14; ++r)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n,
                              "Paragraph %zu of the text runs on to fill its page.\n\n", r);
    }
    snprintf(source + n, sizeof(source) - n, "Last \\dot(y:0.05in) end.}\n");
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    static const char *const steps[][2] = {
        {"y:-0.3in", "y:-0.5in"},                    /* Further out of its line's box. */
        {"a \\dot here", "a \\dot(x:-0.05in) here"}, /* One added. */
        {"Next line", "The next line"},              /* Its neighbour's text. */
        {"x:0.5in", "x:0.25in"},                     /* On its own lines. */
        {"Paragraph 12", "Paragraph twelve"},        /* Another page's text. */
        {"\\dot(y:0.05in)", "\\dot"},                /* One removed. */
        /* A captioned figure's, its caption's lines moving with its picture. */
        {"x:0.1in,y:-0.05in", "y:0.2in"},
        {"that moves", "that moves with its picture over a second line of the column"},
        /* A table's, its rules, cells and caption with it. */
        {"x:-0.1in,y:0.05in,", "y:-0.2in,"},
        {"Cell one", "Cell one, longer"},
        /* Only the names a figure's and a table's nudge read. */
        {"lift:-0.05in", "lift:0.15in"},
        {"shift:0.1in", "shift:-0.2in"},
    };
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1993, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        size_t sequence = 1;
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                  equals_cold(session, &report));
        }
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                  equals_cold(session, &report));
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
    }
    puts("PASS an object's x and y nudge follows edits as cold, kept and verified or not");
    return true;
}

/* An object placed free or in the margin, on a line of its own, takes no room (LANGUAGE §5): the
 * text after it stands where it does without the object whatever its leading and size, at its
 * column's top as below other text, and another leading for that text follows as cold. */
static bool no_room_before_any_leading(void)
{
#define FREE "\\ellipse(anchor: free, x: 1in, y: 1in, width: 2in, height: 1in)\n"
#define NOTE "\\rectangle(anchor: outside, width: 0.2in, height: 0.3in)\n"
    static const char *const objects[] = {"", FREE, FREE FREE, NOTE, NOTE FREE};
#undef FREE
#undef NOTE
    static const char *const before[] = {"", "One.\n\n"};
    static const char *const texts[] = {"x", "\\block(leading: 6em){x}",
                                        "\\block(font-size: 60pt){x}", "\\heading(leading: 6em){x}",
                                        "\\list{\n  \\item{\\block(leading: 6em){x}}\n}"};
    for (size_t row = 0; row < 2 * sizeof(texts) / sizeof(*texts); ++row)
    {
        litryn_native_edit_stop plain = {0};
        for (size_t object = 0; object < sizeof(objects) / sizeof(*objects); ++object)
        {
            char source[512];
            snprintf(source, sizeof(source), "\\paginate(text){\n%s%s%s\n}\n", before[row % 2],
                     objects[object], texts[row / 2]);
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1996, &policy,
                                                          source, strlen(source), NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            litryn_native_edit_stop last;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_stop_get(snap.interaction, geometry.identity,
                                              geometry.count * 2 - 1, &last) == LITRYN_OK);
            plain = object ? plain : last;
            CHECK(last.page == plain.page && last.x == plain.x && last.top == plain.top &&
                  last.bottom == plain.bottom);
            CHECK(!strstr(source, "6em") || (table_source_edit(session, "6em", "1em", 1, &report) &&
                                             table_source_edit(session, "1em", "4em", 2, &report)));
            litryn_editor_session_destroy(session);
        }
    }
    puts("PASS an object that takes no room leaves the text after it where it stands, whatever its "
         "leading");
    return true;
}

/* A margin note written in a line (LANGUAGE §5) stands beside the line holding it and moves no
 * text: Backspace removes it whole; text typed before it moves it to a later line; its size, a
 * second note and a nudge follow; each, and Undo, equal to cold, cold and under the worker's
 * policy. */
/* A margin note written in its line, `note` its spelling and `tail` its last bytes, its `anchor`
 * option `anchor` and `nudged` the same with a nudge. */
static bool margin_note_line_edits(const char *note, const char *tail, const char *anchor,
                                   const char *nudged)
{
    char source[1024], second[256];
    snprintf(source, sizeof(source),
             "\\let(rust:(r:180,g:80,b:40))\n\\artwork(dot){\\ellipse(width:0.1in,height:0.1in,"
             "fill:rust)}\n\\paginate(s,width:3in,height:4in,margin:0.5in){"
             "Alpha beta%s gamma delta epsilon zeta eta theta iota kappa lambda mu nu xi "
             "omicron pi rho sigma.\n\nNext paragraph.\n\nLast one.}\n",
             note);
    snprintf(second, sizeof(second), "Next%s paragraph.", note);
    char typed_after[64], split_after[64];
    snprintf(typed_after, sizeof(typed_after), "%sX gamma", tail);
    snprintf(split_after, sizeof(split_after), "%s \n\ngamma", tail);
    const size_t note_at = strlen("Alpha beta");
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    const char *const steps[][2] = {
        {"height:0.2in", "height:0.4in"}, /* Its size. */
        {"Next paragraph.", second},      /* A second, in a short line. */
        {anchor, nudged},                 /* A nudge. */
        /* Letters either side: the note joins their shaping, `T` and `a` kerned across it. */
        {" gamma delta", "a, gamma delta"},
        {"Alpha beta", "Alpha beT"},
    };
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1995, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        size_t sequence = 1;
#define ML_SETTLED() \
    do \
    { \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK && \
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define ML_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        ML_SETTLED(); \
    } while (0)
        /* The note is one U+FFFC after "beta": Backspace after it removes it whole. */
        CHECK(delete_adjacent(session, note_at + 3, true, false, note_at, false, sequence++));
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(!strstr(bytes, "anchor:outside"));
        }
        ML_SETTLED();
        ML_UNDO();
        CHECK(bytes_are(session, source));
        /* After it: typed just after it, a range across it deleted, Enter after it (the space
         * there ending the paragraph, as written). "Alpha " 0-5, "beta" 6-9, the note 10-12, a
         * space 13, "gamma" from 14. */
        {
            static const struct
            {
                size_t from, to;
                litryn_live_edit_action action;
                const char *text;
            } after[] = {
                {13, 13, LITRYN_LIVE_EDIT_REPLACE_RANGE, "X"},
                {6, 14, LITRYN_LIVE_EDIT_REPLACE_RANGE, ""},
                {14, 14, LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, NULL},
            };

            for (size_t k = 0; k < sizeof(after) / sizeof(after[0]); ++k)
            {
                litryn_live_edit_target from, to;
                CHECK(stop_target(session, after[k].from, false, &from) &&
                      stop_target(session, after[k].to, false, &to));
                from.focus = to.anchor;
                litryn_editor_command c = {.sequence = sequence++,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = from,
                                           .action = after[k].action,
                                           .text = after[k].text,
                                           .length = after[k].text ? strlen(after[k].text) : 0};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                CHECK(k == 1 ? !strstr(bytes, "anchor:outside")
                             : strstr(bytes, k ? split_after : typed_after) != NULL);
                ML_SETTLED();
                ML_UNDO();
                CHECK(bytes_are(session, source));
            }
        }
        /* Words typed before it carry it to a later line. */
        CHECK(type_at(session, 0, 0, "Several more words typed before all of it, ", sequence++));
        ML_SETTLED();
        ML_UNDO();
        CHECK(bytes_are(session, source));
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            ML_SETTLED();
        }
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            ML_UNDO();
        }
        CHECK(bytes_are(session, source));
#undef ML_UNDO
#undef ML_SETTLED
        litryn_editor_session_destroy(session);
    }
    return true;
}

static bool margin_note_line_editing(void)
{
    CHECK(margin_note_line_edits("\\group(anchor:outside,width:0.3in,height:0.2in){\\dot}",
                                 "{\\dot}", "anchor:outside,width:0.3in",
                                 "anchor:outside,y:0.1in,width:0.3in"));
    /* A captionless \\figure in the margin stands in its line as a group does. */
    CHECK(margin_note_line_edits(
        "\\figure(anchor:outside){\\group(width:0.3in,height:0.2in){\\dot}}", "{\\dot}}",
        "figure(anchor:outside)", "figure(anchor:outside,y:0.1in)"));
    puts("PASS a margin note in a line, a group's or a figure's, follows edits as cold: removed "
         "whole, typed after, deleted in a range, split after, carried by typing, resized, added, "
         "nudged and set between letters it is shaped across, cold and under the worker's policy");
    return true;
}

static bool drawn_shape_editing(void)
{
#define DS_HEAD \
    "\\style(b,leading:15pt)\n\\let(rust:(r:180,g:80,b:40))\n" \
    "\\paginate(s,width:3in,height:4in,margin:0.25in){"
#define DS_TAIL \
    " tail.\n\n\\figure(f){\\ellipse(width:1in,height:0.5in,fill:rust) \\caption{Oval}}\n\n" \
    "Then \\union(fill:rust){\\rectangle(width:0.2in,height:0.2in) " \
    "\\ellipse(x:0.1in,width:0.2in,height:0.2in)} end.}\n"
    static const char source[] =
        DS_HEAD "Lead \\rectangle(width:0.25in,height:0.25in,fill:rust)" DS_TAIL;
    static const char typed[] =
        DS_HEAD "Lead X\\rectangle(width:0.25in,height:0.25in,fill:rust)" DS_TAIL;
#undef DS_HEAD
#undef DS_TAIL
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1991, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t sequence = 1;
#define DS_SETTLED() \
    do \
    { \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define DS_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        CHECK(bytes_are(session, source)); \
        DS_SETTLED(); \
    } while (0)
        /* "Lead " 0-4, the shape 5-7 (one U+FFFC). */
        CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(!strstr(bytes, "\\rectangle(width:0.25in"));
        }
        DS_SETTLED();
        DS_UNDO();
        CHECK(type_at(session, 5, 0, "X", sequence++));
        CHECK(bytes_are(session, typed));
        DS_SETTLED();
        DS_UNDO();
        CHECK(type_at(session, 0, 0, "Very ", sequence++));
        DS_SETTLED();
        DS_UNDO();
        static const char *const steps[][2] = {
            {"width:0.25in,height:0.25in,fill:rust", "width:0.75in,height:0.5in,fill:rust"},
            {"g:80", "g:160"},
            {"tail.\n\n",
             "tail.\n\n\\rectangle(width:0.3in,height:0.1in,fill:rust,anchor:above)\n\n"},
            {"\\ellipse(width:1in", "\\ellipse(width:1.5in"},
            {"\\rectangle(width:0.2in,height:0.2in)", "\\rectangle(width:0.4in,height:0.2in)"},
            {"margin:0.25in){", "margin:0.25in){A paragraph before.\n\n"}};
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            DS_SETTLED();
            DS_UNDO();
        }
        /* Two shapes spelled alike share one artwork: a twin written after the first, then the
         * first deleted (the artwork's origin moves to the twin), then the twin resized; each
         * equal to cold, and three Undo steps restore the source. */
        static const char *const twin[][2] = {
            {" tail.", " and \\rectangle(width:0.25in,height:0.25in,fill:rust) tail."},
            {"Lead \\rectangle(width:0.25in,height:0.25in,fill:rust)", "Lead"},
            {"and \\rectangle(width:0.25in", "and \\rectangle(width:0.5in"}};
        for (size_t k = 0; k < sizeof(twin) / sizeof(twin[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, twin[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(twin[k][0]), twin[k][1],
                                                        strlen(twin[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            DS_SETTLED();
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command undo = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt done;
            CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK &&
                  done.status == LITRYN_OK);
            DS_SETTLED();
        }
        CHECK(bytes_are(session, source));
#undef DS_SETTLED
#undef DS_UNDO
        litryn_editor_session_destroy(session);
    }
    puts("PASS shapes in text and figures follow typing, deletion and Source edits of their "
         "options and names, and a twin spelled alike, equal to cold");
    return true;
}

/* An artwork's use written directly in text (LANGUAGE §5) is one object in its line, as a
 * group holding it is: Backspace after it and Delete before it remove the whole `\\mark`; text
 * is typed beside it; Source edits of its artwork's geometry, of its `alt` and of its name, then
 * restored, each equal to cold (a removed declaration refused as a cold session refuses it);
 * random edits over its paragraph equal to cold or refused; as a session's default and with the
 * worker's plan, section and page reuse, verified. */
static bool artwork_use_editing(void)
{
#define AU_HEAD \
    "\\style(b,leading:15pt,font-size:11pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0." \
    "25in,height:0.25in)" \
    "}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
    static const char source[] = AU_HEAD "Lead \\mark tail.}\n";
    static const char removed[] = AU_HEAD "Lead \\space()tail.}\n";
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1986, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        size_t sequence = 1;
#define AU_SETTLED(expected) \
    do \
    { \
        CHECK(bytes_are(session, expected)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define AU_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        AU_SETTLED(source); \
    } while (0)
        /* "Lead " 0-4, the use 5-7 (one U+FFFC), " tail." 8-13. */
        CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
        AU_SETTLED(removed);
        AU_UNDO();
        CHECK(delete_adjacent(session, 5, false, true, 8, true, sequence++));
        AU_SETTLED(removed);
        AU_UNDO();
        CHECK(type_at(session, 5, 0, "X", sequence++));
        AU_SETTLED(AU_HEAD "Lead X\\mark tail.}\n");
        AU_UNDO();
        CHECK(type_at(session, 8, 0, "Y", sequence++));
        AU_SETTLED(AU_HEAD "Lead \\mark()Y tail.}\n");
        AU_UNDO();
        static const char *const steps[][2] = {
            {"width:0.25in,height:0.25in", "width:0.75in,height:0.5in"},
            {"\\mark tail", "\\mark(alt:\"A mark\") tail"},
            {"x:0in,y:0in,width:0.75in", "x:0.25in,y:0in,width:0.75in"},
            {"\\artwork(mark)", "\\artwork(spot)"},
            {"\\artwork(spot)", "\\artwork(mark)"}};
        for (size_t k = 0; k < sizeof(steps) / sizeof(steps[0]); ++k)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, steps[k][0]);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(steps[k][0]), steps[k][1],
                                                        strlen(steps[k][1])};
            litryn_editor_command edit = {.sequence = sequence++,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
            /* Renamed away, `\\mark` is a call to no command and stands in as its bytes (LANGUAGE
             * "Problems and their stand-ins"): warm equals cold there too. */
            CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
        /* Random edits over its paragraph: equal to cold with their braces kept, or refused. */
        size_t commits = 0;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1987, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(random_range_edits(session, 0x1b0d, 40, true, NULL, 0, &commits));
        CHECK(commits);
        litryn_editor_session_destroy(session);

        /* Strong, Emphasis, a named text style, a paragraph style and a composition change over
         * a word and over the whole paragraph, and Enter before and after the object: committed
         * for either form as in the same paragraph without an object, each equal to cold. */
        enum
        {
            ENTER,
            STRONG,
            EMPHASIS,
            NAMED,
            PARAGRAPH_STYLE,
            COMPOSITION
        };

        static const struct
        {
            size_t from, to;
            int kind;
            bool committed; /* As the group-held twin is. */
        } formed[] = {{0, 4, STRONG, true},          {0, 14, STRONG, true},
                      {0, 4, EMPHASIS, true},        {0, 14, EMPHASIS, true},
                      {0, 4, NAMED, true},           {0, 14, NAMED, true},
                      {0, 4, PARAGRAPH_STYLE, true}, {0, 14, PARAGRAPH_STYLE, true},
                      {0, 4, COMPOSITION, true},     {0, 14, COMPOSITION, true},
                      {2, 2, ENTER, true},           {10, 10, ENTER, true}};

        for (size_t k = 0; k < sizeof(formed) / sizeof(formed[0]); ++k)
        {
            bool committed[3];
            for (int held = 0; held < 3; ++held)
            {
                const char *text = held == 2 ? AU_HEAD "Lead XYZ tail.}\n"
                                   : held    ? AU_HEAD "Lead \\group{\\mark} tail.}\n"
                                             : source;
                CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1988,
                                                              &policy, text, strlen(text), NULL, 0,
                                                              NULL, &session) == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                litryn_live_edit_target a, b;
                CHECK(stop_target(session, formed[k].from, false, &a));
                if (formed[k].to != formed[k].from)
                {
                    CHECK(stop_target(session, formed[k].to, true, &b));
                    a.focus = b.anchor;
                }
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = a,
                                           .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
                if (formed[k].kind == STRONG || formed[k].kind == EMPHASIS)
                {
                    c.kind = LITRYN_EDITOR_SET_FORMAT;
                    c.format_visual = true;
                    c.wrapper = formed[k].kind == STRONG ? LITRYN_AUTHORED_WRAPPER_STRONG
                                                         : LITRYN_AUTHORED_WRAPPER_EMPHASIS;
                    c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
                }
                else if (formed[k].kind == NAMED || formed[k].kind == PARAGRAPH_STYLE)
                {
                    c.kind = formed[k].kind == NAMED ? LITRYN_EDITOR_TEXT_STYLE
                                                     : LITRYN_EDITOR_PARAGRAPH_STYLE;
                    c.format_visual = true;
                    c.style = "b";
                }
                else if (formed[k].kind == COMPOSITION)
                {
                    c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
                    c.format_visual = true;
                    c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
                    c.composition_amount = 0;
                }
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed[held] = receipt.status == LITRYN_OK && receipt.update.committed;
                if (committed[held])
                {
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                }
                litryn_editor_session_destroy(session);
            }
            if (committed[0] != committed[1] || committed[1] != formed[k].committed ||
                !committed[2])
            {
                fprintf(stderr, "use in text, case %zu: written %d, group-held %d, none %d\n", k,
                        committed[0], committed[1], committed[2]);
                CHECK(false);
            }
        }

        /* A paragraph style in a scope of its own replaces its name; an item's and a cell's is
         * its own `style:` option (a bare cell's written as the \\cell holding its text, never
         * round the table); Enter at the object's own stops splits its paragraph there. Each
         * commit equal to cold, each refusal keeping the bytes. */
        static const struct
        {
            const char *text;
            size_t from, to;
            bool after;
            int kind;
            const char *expected; /* NULL: refused. */
        } placed[] = {
            {"\\style(c,leading:16pt)\n" AU_HEAD "\\block(c){Lead \\mark tail.}}\n", 0, 14, false,
             PARAGRAPH_STYLE, "\\block(b){Lead \\mark tail.}"},
            {"\\style(c,leading:16pt)\n" AU_HEAD "\\block(c){Lead \\mark tail.}}\n", 0, 14, false,
             COMPOSITION, "\\block(c, hyphenate: false){Lead \\mark tail.}"},
            {AU_HEAD "\\table{\\row{Lead \\mark tail | x}}}\n", 0, 13, false, PARAGRAPH_STYLE,
             "\\row{\\cell(style: b){Lead \\mark tail} | x}"},
            {AU_HEAD "\\table{\\row{Lead \\mark tail | x}}}\n", 0, 13, false, COMPOSITION,
             "\\row{\\cell(hyphenate: false){Lead \\mark tail} | x}"},
            {AU_HEAD "\\table{\\row{\\cell{Lead \\mark tail} | x}}}\n", 0, 13, false,
             PARAGRAPH_STYLE, "\\row{\\cell(style: b){Lead \\mark tail} | x}"},
            {AU_HEAD "\\list{\\item{Lead \\mark tail.}}}\n", 3, 17, false, PARAGRAPH_STYLE,
             "\\item(style: b){Lead \\mark tail.}"},
            {source, 5, 5, false, ENTER, "Lead \n\n\\mark tail."},
            {source, 8, 8, true, ENTER, "Lead \\mark\n\n tail."},
            /* A span with options is read in its paragraph's window; an underline is a fixed
             * wrapper the whole projection reads, as a strike is. */
            {AU_HEAD "Lead \\color((r: 160, g: 40, b: 20)){word} tail.}\n", 0, 15, false,
             PARAGRAPH_STYLE, "\\block(b){Lead \\color((r: 160, g: 40, b: 20)){word} tail.}"},
            {AU_HEAD "Lead \\color((r: 160, g: 40, b: 20)){word} tail.}\n", 0, 15, false,
             COMPOSITION, "{Lead \\color((r: 160, g: 40, b: 20)){word} tail.}}"},
            {AU_HEAD "Lead \\underline{word} tail.}\n", 0, 15, false, PARAGRAPH_STYLE,
             "\\block(b){Lead \\underline{word} tail.}"},
            {AU_HEAD "Lead \\underline{word} tail.}\n", 0, 15, false, COMPOSITION,
             "{Lead \\underline{word} tail.}}"},
            /* A note's mark, a \ref's label and inline maths are atoms of the paragraph's flow
             * as an object is: its style and composition are committed round all of it. */
            {AU_HEAD "ab\\footnote{N} cd ef.}\n", 0, 2, false, PARAGRAPH_STYLE,
             "\\block(b){ab\\footnote{N} cd ef.}"},
            {AU_HEAD "ab\\footnote{N} cd ef.}\n", 0, 2, false, COMPOSITION,
             "{ab\\footnote{N} cd ef.}}"},
            {AU_HEAD "ab\\endnote{N} cd ef.\n\nMore.\n\n\\endnotes}\n", 0, 2, false,
             PARAGRAPH_STYLE, "\\block(b){ab\\endnote{N} cd ef.}\n\nMore."},
            {AU_HEAD "ab\\endnote{N} cd ef.\n\nMore.\n\n\\endnotes}\n", 0, 2, false, COMPOSITION,
             "\\block(hyphenate: false){ab\\endnote{N} cd ef.}\n\nMore."},
            {AU_HEAD "\\heading(t){T}\n\nab\\ref(t) cd ef.}\n", 1, 3, false, PARAGRAPH_STYLE,
             "\\block(b){ab\\ref(t) cd ef.}"},
            {AU_HEAD "\\heading(t){T}\n\nab\\ref(t) cd ef.}\n", 1, 3, false, COMPOSITION,
             "{ab\\ref(t) cd ef.}}"},
        };

        for (size_t k = 0; k < sizeof(placed) / sizeof(placed[0]); ++k)
        {
            const char *text = placed[k].text;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1989, &policy,
                                                          text, strlen(text), NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target a, b;
            CHECK(stop_target(session, placed[k].from, placed[k].after, &a));
            if (placed[k].to != placed[k].from)
            {
                CHECK(stop_target(session, placed[k].to, true, &b));
                a.focus = b.anchor;
            }
            litryn_editor_command c = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = a,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            if (placed[k].kind == PARAGRAPH_STYLE)
            {
                c.kind = LITRYN_EDITOR_PARAGRAPH_STYLE;
                c.format_visual = true;
                c.style = "b";
            }
            else if (placed[k].kind == COMPOSITION)
            {
                c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
                c.format_visual = true;
                c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
                c.composition_amount = 0;
            }
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool done = receipt.status == LITRYN_OK && receipt.update.committed;
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (done != (placed[k].expected != NULL) ||
                (done && !strstr(bytes, placed[k].expected)))
            {
                fprintf(stderr, "use in text, placed %zu %s (%d %d %u): %.*s\n", k,
                        done ? "committed" : "refused", (int)receipt.status,
                        (int)receipt.format.reason, receipt.edit_refusal, (int)length, bytes);
                CHECK(false);
            }
            case_line = (int)k;
            if (done)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
                CHECK(report.phase == LITRYN_LIVE_READY);
                CHECK(equals_cold(session, &report));
            }
            else
            {
                CHECK(bytes_are(session, text));
            }
            litryn_editor_session_destroy(session);
        }
#undef AU_UNDO
#undef AU_SETTLED
    }
#undef AU_HEAD
    puts("PASS an artwork's use in text is one object in its line: removed whole, typed beside, "
         "following its artwork, its alt and its name, equal to cold");
    return true;
}

/* Whether the session's problem list holds warnings alone (4000 up, LANGUAGE §12). */
static bool warnings_only(const litryn_editor_session *session)
{
    litryn_editor_problem problems[16];
    const size_t count = litryn_editor_session_problems_from(session, 0, problems, 16);
    for (size_t i = 0; i < count && i < 16; ++i)
    {
        if (problems[i].code < 4000)
        {
            fprintf(stderr, "problem %zu at %zu-%zu\n", problems[i].code, problems[i].from,
                    problems[i].to);
            return false;
        }
    }
    return count <= 16;
}

/* A paragraph style or a composition change writes the paragraph's new scope round its text and
 * closes it before the line ending that ends it, so the blank line after it keeps separating it
 * from what follows: before \\endnotes, a \\heading or a paragraph, after a final comment, with
 * CRLF line endings, and among a scope's paragraphs; and in a \\block followed on the next line by
 * a \\heading or \\endnotes, which stand alone there (LANGUAGE §12 "Paragraphs"). Each written
 * exactly, with no problem, and equal to cold, as the session's default and with the worker's
 * plan, section and page reuse verified. Delete at the end of the paragraph does nothing before
 * \\endnotes and takes a \\heading's text after it into the paragraph, as in Word; Backspace at the
 * start of a paragraph after a heading joins it to the heading, and at a heading's start after a
 * block joins the heading's text to the block's paragraph (EDITING "Enter in a heading or a list
 * item"). */
static bool paragraph_scopes_keep_separators(void)
{
#define PS_HEAD \
    "\\style(b,leading:15pt)\n\\style(c,leading:16pt)\n" \
    "\\paginate(s,width:3in,height:3in,margin:0.25in){"

    enum
    {
        STYLE,
        COMPOSITION,
        DELETE,
        BACKSPACE
    };

    static const struct
    {
        const char *text;
        size_t from, to;
        int kind;
        const char *expected; /* NULL: refused, the bytes kept. */
    } rows[] = {
        {PS_HEAD "More.\n\n\\endnotes}\n", 0, 4, STYLE,
         PS_HEAD "\\block(b){More.}\n\n\\endnotes}\n"},
        {PS_HEAD "More.\n\n\\endnotes}\n", 0, 4, COMPOSITION,
         PS_HEAD "\\block(hyphenate: false){More.}\n\n\\endnotes}\n"},
        {PS_HEAD "More.\n\n\\heading{H}}\n", 0, 4, STYLE,
         PS_HEAD "\\block(b){More.}\n\n\\heading{H}}\n"},
        {PS_HEAD "More.\n\nNext.}\n", 0, 4, STYLE, PS_HEAD "\\block(b){More.}\n\nNext.}\n"},
        {PS_HEAD "More. \n-- c\n\n\\endnotes\n}\n", 0, 4, STYLE,
         PS_HEAD "\\block(b){More.} \n-- c\n\n\\endnotes\n}\n"},
        {PS_HEAD "More.\r\n\r\n\\heading{H}\r\n}\n", 0, 4, COMPOSITION,
         PS_HEAD "\\block(hyphenate: false){More.}\r\n\r\n\\heading{H}\r\n}\n"},
        {PS_HEAD "\\block(c){One.\n\nTwo.}\n\n\\endnotes}\n", 0, 3, STYLE,
         PS_HEAD "\\block(c){\\block(b){One.}\n\nTwo.}\n\n\\endnotes}\n"},
        {PS_HEAD "\\block(c){One.\n\nTwo.}\n\n\\endnotes}\n", 4, 7, STYLE,
         PS_HEAD "\\block(c){One.\n\n\\block(b){Two.}}\n\n\\endnotes}\n"},
        {PS_HEAD "More.\n\n\\endnotes}\n", 5, 5, DELETE, NULL},
        {PS_HEAD "More.\n\n\\heading{H}}\n", 5, 5, DELETE, PS_HEAD "More.H}\n"},
        /* Backspace after a heading joins the paragraph to it, as after Enter's split. */
        {PS_HEAD "\\heading{H}\n\nMore.}\n", 1, 1, BACKSPACE, PS_HEAD "\\heading{HMore.}}\n"},
        {PS_HEAD "\\block(c){More.}\n\\heading{H}}\n", 0, 4, STYLE,
         PS_HEAD "\\block(b){More.}\n\\heading{H}}\n"},
        {PS_HEAD "\\block(c){More.}\n\\endnotes}\n", 0, 4, COMPOSITION,
         PS_HEAD "\\block(c, hyphenate: false){More.}\n\\endnotes}\n"},
        {PS_HEAD "\\block(c){More.}\n\\heading{H}}\n", 5, 5, DELETE,
         PS_HEAD "\\block(c){More.H}}\n"},
        /* Backspace at a heading's start joins its text to the block's paragraph before it, the
         * earlier one's kind kept, as Word joins paragraphs. */
        {PS_HEAD "\\block(c){More.}\n\\heading{H}}\n", 5, 5, BACKSPACE,
         PS_HEAD "\\block(c){More.H}}\n"},
        {PS_HEAD "\\block(c){More.}\n\\endnotes}\n", 5, 5, DELETE, NULL},
        /* The text right under a heading is a paragraph of its own. */
        {PS_HEAD "\\heading{H}\n\\block(c){More.}\n\\heading{I}\nNext.}\n", 7, 11, STYLE,
         PS_HEAD "\\heading{H}\n\\block(c){More.}\n\\heading{I}\n\\block(b){Next.}}\n"},
    };

    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t k = 0; k < sizeof(rows) / sizeof(*rows); ++k)
        {
            case_line = (int)k;
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            const char *text = rows[k].text;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2093, &policy,
                                                          text, strlen(text), NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && warnings_only(session));
            bool done = false;
            if (rows[k].kind == DELETE || rows[k].kind == BACKSPACE)
            {
                CHECK(caret_delete(session, rows[k].from, rows[k].kind == DELETE, 0,
                                   rows[k].kind == DELETE, 1, &done));
            }
            else
            {
                litryn_live_edit_target a, b;
                CHECK(stop_target(session, rows[k].from, false, &a) &&
                      stop_target(session, rows[k].to, true, &b));
                a.focus = b.anchor;
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_PARAGRAPH_STYLE,
                                           .target = a,
                                           .format_visual = true};
                c.style = "b";
                if (rows[k].kind == COMPOSITION)
                {
                    c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
                    c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
                    c.composition_amount = 0;
                }
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                done = receipt.status == LITRYN_OK && receipt.update.committed;
            }
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (done != (rows[k].expected != NULL) ||
                (done &&
                 (length != strlen(rows[k].expected) || memcmp(bytes, rows[k].expected, length))))
            {
                fprintf(stderr, "paragraph scope %zu %s: %.*s\n", k, done ? "committed" : "refused",
                        (int)length, bytes);
                CHECK(false);
            }
            if (done)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && warnings_only(session) &&
                      equals_cold(session, &report));
            }
            else
            {
                CHECK(bytes_are(session, text));
            }
            litryn_editor_session_destroy(session);
        }
    }
#undef PS_HEAD
    puts("PASS a paragraph's new scope closes before its line ending: the blank line after it "
         "stays, before \\endnotes, a heading or a paragraph, equal to cold");
    return true;
}

/* Text beside a note's mark, a \\ref's label or an inline object in a scope or an item (one atom
 * of its paragraph's flow): a caret's Enter splits its paragraph there and a word after a mark is
 * deleted, each written as expected and equal to cold, as the session's default and with the
 * worker's plans, sections and pages reused and verified; in an item's paragraph Enter stays
 * refused. Logical offsets: "ab" 0-1, the mark 2, " cd ef" from 3; beside the heading "T" 0,
 * "ab" 1-2 and the label 3, " cd ef" from 4; in the scope "Lead " 0-4. */
static bool beside_atoms_editing(void)
{
#define BA_ART "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n"

    static const struct
    {
        const char *source;
        size_t from, to;
        bool enter;
        const char *expected;
    } rows[] = {
        {"\\paginate(s){ab\\footnote{N} cd ef.}\n", 6, 6, true,
         "\\paginate(s){ab\\footnote{N} cd\n\n ef.}\n"},
        {"\\paginate(s){ab\\endnote{N} cd ef.\n\n\\endnotes}\n", 6, 6, true,
         "\\paginate(s){ab\\endnote{N} cd\n\n ef.\n\n\\endnotes}\n"},
        {"\\paginate(s){ab\\footnote{N} cd ef.}\n", 4, 7, false,
         "\\paginate(s){ab\\footnote{N} ef.}\n"},
        {"\\paginate(s){ab\\footnote{N} cd ef.}\n", 3, 6, false,
         "\\paginate(s){ab\\footnote{N} ef.}\n"},
        {"\\paginate(s){\\heading(t){T}\n\nab\\ref(t) cd ef.}\n", 8, 8, true,
         "\\paginate(s){\\heading(t){T}\n\nab\\ref(t) cd \n\nef.}\n"},
        {"\\paginate(s){\\heading(t){T}\n\nab\\ref(t) cd ef.}\n", 4, 7, false,
         "\\paginate(s){\\heading(t){T}\n\nab\\ref(t) ef.}\n"},
        {"\\style(c,leading:16pt)\n" BA_ART "\\paginate(s){\\block(c){Lead \\mark tail.}}\n", 2, 2,
         true, "\\paginate(s){\\block(c){Le\n\nad \\mark tail.}}\n"},
        {BA_ART "\\paginate(s){\\list{\\item{Lead \\mark tail.}}}\n", 5, 5, true,
         "\\paginate(s){\\list{\\item{Le}\n\\item{ad \\mark tail.}}}\n"},
        {BA_ART "\\paginate(s){\\list{\\item{Lead XYZ tail.}}}\n", 5, 5, true,
         "\\paginate(s){\\list{\\item{Le}\n\\item{ad XYZ tail.}}}\n"},
    };

#undef BA_ART
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      litryn_allocator_system(), 2071, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            CHECK(range_edit(session, rows[row].from, false, rows[row].to,
                             rows[row].to != rows[row].from, "", rows[row].enter, 1, &committed));
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            if (committed != (rows[row].expected != NULL) ||
                (committed && !strstr(bytes, rows[row].expected)))
            {
                fprintf(stderr, "beside atoms: row %zu %s: %.*s\n", row,
                        committed ? "committed" : "refused", (int)length, bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
        }
    }
    puts("PASS Enter and deletion beside a note's mark, a \\ref's label and an object in a scope, "
         "equal to cold, plain and with plan, section and page reuse verified");
    return true;
}

/* A field in text (`\page-number`, `\page-count`, a `\ref`, a note's mark) is one object of its
 * paragraph (EDITING "Stops"): Enter at each of its construct's ends, beside text and where it
 * ends or starts its paragraph, a paragraph style at a caret beside it and over its whole
 * paragraph and a composition change at a caret each commit (the style and composition written
 * round all of the paragraph, the field inside), equal to cold, and Undo restores the bytes
 * exactly. */
static bool fields_in_text_editing(void)
{
#define FT_HEAD "\\style(b,leading:16pt)\n\\paginate(s){"

    static const struct
    {
        const char *source;
        const char *field;
    } rows[] = {
        {FT_HEAD "Lead \\page-number tail.}\n", "\\page-number"},
        {FT_HEAD "Lead \\page-count tail.}\n", "\\page-count"},
        {FT_HEAD "\\heading(t){T}\n\nLead \\ref(t) tail.}\n", "\\ref(t)"},
        {FT_HEAD "Lead\\footnote{n} tail.}\n", "\\footnote{n}"},
        {FT_HEAD "Lead\\endnote{n} tail.\n\n\\endnotes}\n", "\\endnote{n}"},
        {FT_HEAD "Lead and \\page-number}\n", "\\page-number"},
        {FT_HEAD "\\page-number lead}\n", "\\page-number"},
        {FT_HEAD "Lead and \\page-count}\n", "\\page-count"},
        {FT_HEAD "Lead and\\footnote{n}}\n", "\\footnote{n}"},
    };

#undef FT_HEAD
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            const char *source = rows[row].source;
            const size_t start = (size_t)(strstr(source, rows[row].field) - source);
            const size_t end = start + strlen(rows[row].field);
            /* The field's paragraph: from its first byte to its last. */
            const char *open = strstr(source, "\\paginate(s){") + 13;
            const char *blank = strstr(open, "\n\n");
            if (blank && blank < source + start)
            {
                open = blank + 2;
            }
            const char *close = strstr(source + end, "\n\n");
            const char *brace = strstr(source + end, "}\n");
            if (!close || brace < close)
            {
                close = brace;
            }
            /* Enter before and after the field; a paragraph style at a caret and over the
             * paragraph, and a composition change at a caret, each written round all of it. */
            for (int step = 0; step < 5; ++step)
            {
                case_line = (int)(row * 5 + (size_t)step);
                char wrapped[256] = "";
                if (step >= 2)
                {
                    CHECK(snprintf(wrapped, sizeof(wrapped), "%.*s\\block(%s){%.*s}%s",
                                   (int)(open - source), source,
                                   step == 4 ? "hyphenate: false" : "b", (int)(close - open), open,
                                   close) < (int)sizeof(wrapped));
                }
                litryn_live_policy policy = session_policy();
                policy.editable = true;
                if (mode)
                {
                    policy.native = &worker;
                }
                litryn_editor_session *session;
                CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2072,
                                                              &policy, source, strlen(source), NULL,
                                                              0, NULL, &session) == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                const litryn_u64 revision = litryn_editor_session_state(session).revision;
                litryn_editor_receipt receipt;
                /* A caret at the field's start or end: its own stop there. */
                const size_t at = step == 1 ? end : start;
                litryn_editor_command q = {.revision = revision, .from = at, .to = at};
                CHECK(litryn_editor_session_reveal(session, &q, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                litryn_live_edit_target caret = receipt.reveal;
                litryn_editor_command c = {.sequence = 1,
                                           .revision = revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = caret,
                                           .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
                if (step == 4)
                {
                    c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
                    c.format_visual = true;
                    c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
                    c.composition_amount = 0;
                }
                else if (step >= 2)
                {
                    c.kind = LITRYN_EDITOR_PARAGRAPH_STYLE;
                    c.format_visual = true;
                    c.style = "b";
                    if (step == 3)
                    {
                        litryn_editor_command whole = {.revision = revision,
                                                       .from = (size_t)(open - source),
                                                       .to = (size_t)(close - source)};
                        CHECK(litryn_editor_session_reveal(session, &whole, &receipt) ==
                                  LITRYN_OK &&
                              receipt.status == LITRYN_OK && receipt.has_selection);
                        c.target = receipt.reveal;
                    }
                }
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
                if (!committed)
                {
                    fprintf(stderr,
                            "field in text: row %zu step %d refused (status %d, reasons %u, %d)\n",
                            row, step, (int)receipt.status, receipt.edit_refusal,
                            (int)receipt.format.reason);
                }
                CHECK(committed);
                if (step >= 2)
                {
                    CHECK(bytes_are(session, wrapped));
                }
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                litryn_editor_command undo = {.sequence = 2,
                                              .revision =
                                                  litryn_editor_session_state(session).revision,
                                              .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                CHECK(bytes_are(session, source));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                litryn_editor_session_destroy(session);
            }
        }
    }
    puts("PASS Enter, a paragraph style and a composition change beside a page number, a page "
         "count, a reference's label and a note's mark, written round the whole paragraph, equal "
         "to cold, Undo exact, plain and with reuse verified");
    return true;
}

static bool inline_object_editing(void)
{
#define IO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)" \
    "}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define IO_OBJECT "\\group(width:0.25in,height:0.25in){\\mark}"
    static const char source[] = IO_HEAD "Lead " IO_OBJECT " tail.}\n";
    static const char removed[] = IO_HEAD "Lead \\space()tail.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1981, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    size_t sequence = 1;
#define IO_UNDO() \
    do \
    { \
        litryn_editor_command undo = {.sequence = sequence++, \
                                      .revision = litryn_editor_session_state(session).revision, \
                                      .kind = LITRYN_EDITOR_UNDO}; \
        litryn_editor_receipt done; \
        CHECK(litryn_editor_session_execute(session, &undo, &done) == LITRYN_OK && \
              done.status == LITRYN_OK); \
        CHECK(bytes_are(session, source)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
#define IO_SETTLED(expected) \
    do \
    { \
        CHECK(bytes_are(session, expected)); \
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK); \
        CHECK(report.phase == LITRYN_LIVE_READY); \
        CHECK(equals_cold(session, &report)); \
    } while (0)
    /* "Lead " 0-4, the object 5-7 (one U+FFFC), " tail." 8-13. Backspace after it and Delete
     * before it: its own stops, one range over the construct, the spaces beside it kept. */
    CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
    IO_SETTLED(removed);
    IO_UNDO();
    CHECK(delete_adjacent(session, 5, false, true, 8, true, sequence++));
    IO_SETTLED(removed);
    IO_UNDO();
    /* From the text's own stops beside it: a collapsed Backspace or Delete. */
    bool committed = false;
    CHECK(caret_delete(session, 8, false, 0, false, sequence++, &committed) && committed);
    IO_SETTLED(removed);
    IO_UNDO();
    CHECK(caret_delete(session, 5, true, 0, true, sequence++, &committed) && committed);
    IO_SETTLED(removed);
    IO_UNDO();
    /* A selection of it, which takes one of the spaces along; one holding it; and text elsewhere in
     * its paragraph. */
    CHECK(range_edit(session, 5, false, 8, true, "", false, sequence++, &committed) && committed);
    IO_SETTLED(IO_HEAD "Lead tail.}\n");
    IO_UNDO();
    CHECK(range_edit(session, 2, false, 10, false, "", false, sequence++, &committed) && committed);
    IO_SETTLED(IO_HEAD "Leail.}\n");
    IO_UNDO();
    CHECK(delete_adjacent(session, 14, true, false, 13, false, sequence++));
    IO_SETTLED(IO_HEAD "Lead " IO_OBJECT " tail}\n");
    IO_UNDO();
    CHECK(range_edit(session, 9, false, 11, false, "", false, sequence++, &committed) && committed);
    IO_SETTLED(IO_HEAD "Lead " IO_OBJECT " il.}\n");
    IO_UNDO();
    /* Arrows step over it: Right from before it to after it, Left back. */
    {
        litryn_live_edit_target from;
        CHECK(stop_target(session, 5, false, &from));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, from.anchor,
                                      LITRYN_NATIVE_EDIT_RIGHT, 0, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 8);
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, hit.stop.id,
                                      LITRYN_NATIVE_EDIT_LEFT, 0, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 5);
    }
    /* Copying a selection holding it copies the text round it: it is no text (its U+FFFC would
     * paste as a character), so alone it copies as none, its source beside it. */
    {
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, 2, false, &a) && stop_target(session, 10, false, &b));
        a.focus = b.anchor;
        size_t copied = 0;
        char text[16];
        CHECK(litryn_editor_session_extract(session, a, NULL, 0, &copied) == LITRYN_OK &&
              copied == 5);
        CHECK(litryn_editor_session_extract(session, a, text, 4, &copied) == LITRYN_ERROR_LIMIT);
        CHECK(litryn_editor_session_extract(session, a, text, sizeof(text), &copied) == LITRYN_OK &&
              copied == 5 && !memchr(text, 0xEF, copied));
        CHECK(stop_target(session, 5, false, &a) && stop_target(session, 8, false, &b));
        a.focus = b.anchor;
        litryn_vector held = {0};
        CHECK(litryn_editor_session_extract(session, a, NULL, 0, &copied) == LITRYN_OK && !copied);
        CHECK(litryn_vector_init(&held, litryn_allocator_system(), 1, 1) == LITRYN_OK &&
              litryn_editor_session_copy_source(session, a, &held) == LITRYN_OK && held.length &&
              *(const char *)held.data == '\\');
        litryn_vector_destroy(&held);
        CHECK(stop_target(session, 9, false, &a) && stop_target(session, 11, false, &b));
        a.focus = b.anchor;
        CHECK(litryn_editor_session_extract(session, a, NULL, 0, &copied) == LITRYN_OK &&
              copied == 2);
    }
    /* Typing over a selection holding it replaces it with the rest (EDITING "The general
     * edit"). */
    CHECK(range_edit(session, 2, false, 10, false, "Z", false, sequence++, &committed) &&
          committed);
    IO_SETTLED(IO_HEAD "LeZail.}\n");
    IO_UNDO();
    /* Typing at its stops and beside them goes into the neighbouring text. */
    CHECK(type_at(session, 5, 0, "X", sequence++));
    IO_SETTLED(IO_HEAD "Lead X" IO_OBJECT " tail.}\n");
    IO_UNDO();
    CHECK(type_at(session, 8, 0, "Y", sequence++));
    IO_SETTLED(IO_HEAD "Lead " IO_OBJECT "Y tail.}\n");
    IO_UNDO();
    {
        litryn_live_edit_target after;
        CHECK(stop_target(session, 8, true, &after));
        litryn_editor_command c = {.sequence = sequence++,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = after,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "Z",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        IO_SETTLED(IO_HEAD "Lead " IO_OBJECT "Z tail.}\n");
        IO_UNDO();
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* Random edits over the paragraph, in a session of their own (receipts count from one): equal
     * to cold with their braces kept, or refused. */
    size_t commits = 0;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1983, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(random_range_edits(session, 0x1b0c, 40, true, NULL, 0, &commits));
    printf("inline objects: %zu of 40 random edits committed\n", commits);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* An object alone in its paragraph leaves that paragraph empty, a `\blankline`, as deleting
     * a whole paragraph's text does; alone in its story it leaves the story's braces empty. */
    static const char alone[] = IO_HEAD "Lead.\n\n" IO_OBJECT "\n\nTail.}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1982, &policy,
                                                  alone, sizeof(alone) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    CHECK(delete_adjacent(session, 8, true, false, 5, false, sequence++));
    CHECK(bytes_are(session, IO_HEAD "Lead.\n\n\\blankline\n\nTail.}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    static const char only[] = IO_HEAD IO_OBJECT "}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1984, &policy, only,
                                                  sizeof(only) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    CHECK(delete_adjacent(session, 3, true, false, 0, false, sequence++));
    CHECK(bytes_are(session, IO_HEAD "}\n"));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* With plans reused: Source edits to an object's width, height or picture alone, its text
     * unchanged, recompose its lines as a cold compile does; between two heights below the text's
     * its lines stay and its paint moves. */
    {
#define IS_HEAD \
    "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:justify)\n" \
    "\\document(style: basic)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in," \
    "height:0.25in)}\n\\artwork(dot){\\ellipse(x:0in,y:0in,width:0.2in,height:0.2in)}\n" \
    "\\page(p,width:3in,height:3in,bleed:0in){\n" \
    "  \\frame(f,x:0.5in,y:0.5in,width:2in,height:2in,inset:0in,gutter:0in,columns:1)\n" \
    "}\n\\story(s,through:[f]){The swatch "
        static const char sized[] = IS_HEAD "\\group(width:0.25in,height:0.25in){\\mark} stands in "
                                            "a justified line of words, and the next lines follow "
                                            "it to the end of the paragraph.}\n";
        litryn_live_native_policy native = session_native;
        native.reuse_plans = true;
        litryn_live_policy reused = session_policy();
        reused.native = &native;
        reused.editable = true;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1985, &reused,
                                                      sized, sizeof(sized) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));

        static const struct
        {
            const char *from, *to;
        } edits[] = {{"width:0.25in,height:0.25in){", "width:0.75in,height:0.25in){"},
                     {"width:0.75in,height:0.25in){", "width:0.75in,height:0.5in){"},
                     {"{\\mark}", "{\\dot}"},
                     {"height:0.5in){", "height:0.1in){"},
                     {"height:0.1in){", "height:0.05in){"},
                     {"The swatch ", "The small swatch "}};

        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const char *found = strstr(bytes, edits[i].from);
            CHECK(found);
            const size_t at = (size_t)(found - bytes);
            const litryn_editor_source_change change = {at, at + strlen(edits[i].from), edits[i].to,
                                                        strlen(edits[i].to)};
            litryn_editor_command edit = {.sequence = 1 + i,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
#undef IS_HEAD
    }
#undef IO_UNDO
#undef IO_SETTLED
#undef IO_HEAD
#undef IO_OBJECT
    puts("PASS inline objects: one cell, removed whole by Backspace, Delete or a selection; typed "
         "beside; Source edits to their size or picture; equal to cold");
    return true;
}

/* Text in a placed SVG set in the document's declared face: the session's proof
 * equals a cold session's, with plans and pages reused and verified and without, after a Source
 * edit moving the image, other bytes under the drawing's path (other words: other outlines; text
 * on a path, fitted, stroked, spaced and kept, an elliptic gradient and its box widened,
 * decorations in each style, bent along a path and of groups, skipping ink and not, then back), and
 * the face's declaration renamed away and back (the drawing refused at the image, as cold, then
 * set again), and other font bytes under the declared file. A prepare failing at any allocation
 * leaves nothing behind. */
static bool svg_text_follows_edits(void)
{
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\page(p,width:4in,height:3in){\\image(\"images/label.svg\","
                                 "x:0.5in,y:0.5in)}\n";
    static const char first[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><text x=\"100\" y=\"50\" font-family=\"Tinos\" font-size=\"20\" "
        "text-anchor=\"middle\" fill=\"#a03020\">North Cape</text></svg>";
    static const char second[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><text x=\"100\" y=\"50\" font-family=\"Tinos\" font-size=\"20\" "
        "text-anchor=\"middle\" fill=\"#a03020\">South Cape</text></svg>";
    /* SVG text on a path filled with a gradient across its glyph cells, fitted by textLength,
     * stroked, letter-spaced, decorated and with its spaces kept. */
    static const char third[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><path id=\"a\" d=\"M 10 80 Q 100 0 190 80\"/><linearGradient id=\"g\" "
        "x2=\"0\" y2=\"1\"><stop stop-color=\"#a03020\"/><stop offset=\"1\" "
        "stop-color=\"#203050\"/></linearGradient></defs><g font-family=\"Tinos\" "
        "font-size=\"16\"><text text-anchor=\"middle\" fill=\"url(#g)\"><textPath href=\"#a\" "
        "startOffset=\"50%\" method=\"stretch\">North Cape</textPath></text><text x=\"20\" "
        "y=\"90\" textLength=\"80\" "
        "lengthAdjust=\"spacingAndGlyphs\" fill=\"#fff\" stroke=\"#a03020\">Light</text>"
        "<text x=\"110\" y=\"90\" letter-spacing=\"2\" xml:space=\"preserve\" "
        "text-decoration=\"underline line-through\">a  b</text></g></svg>";
    /* A radial box gradient on text, an ellipse across its box; then the box wider alone
     * (elliptical radial gradients): each equal to cold. */
    static const char ellipse[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><radialGradient id=\"r\"><stop stop-color=\"#f0e0a0\"/><stop offset=\"1\" "
        "stop-color=\"#203050\"/></radialGradient></defs><text x=\"20\" y=\"50\" "
        "font-family=\"Tinos\" font-size=\"20\" fill=\"url(#r)\">North</text></svg>";
    static const char wider[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><radialGradient id=\"r\"><stop stop-color=\"#f0e0a0\"/><stop offset=\"1\" "
        "stop-color=\"#203050\"/></radialGradient></defs><text x=\"20\" y=\"50\" "
        "font-family=\"Tinos\" font-size=\"20\" fill=\"url(#r)\">North Cape</text></svg>";
    /* Decorations dashed, double, dotted and wavy, one 3 units thick (decoration
     * styles), equal to cold. */
    static const char styled[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><g font-family=\"Tinos\" font-size=\"16\"><text x=\"10\" y=\"20\" "
        "style=\"text-decoration: underline dashed\">North</text><text x=\"10\" y=\"45\" "
        "style=\"text-decoration: overline double\">Cape</text><text x=\"10\" y=\"70\" "
        "style=\"text-decoration: line-through dotted 3px\">bearing</text><text x=\"100\" "
        "y=\"70\" rotate=\"20\" style=\"text-decoration: underline wavy\">true north</text>"
        "</g></svg>";
    /* Decorations bent with stretched path text, one round a circle across its start. */
    static const char bent[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><path id=\"rope\" d=\"M10 60 Q100 20 190 60\"/><circle id=\"o\" cx=\"100\" "
        "cy=\"50\" r=\"30\"/></defs><g font-family=\"Tinos\" font-size=\"12\"><text "
        "style=\"text-decoration: underline wavy\"><textPath href=\"#rope\" "
        "method=\"stretch\">a harbour of refuge</textPath></text><text text-decoration=\"overline "
        "line-through\"><textPath href=\"#o\" method=\"stretch\" startOffset=\"90%\">round "
        "about</textPath></text></g></svg>";
    /* Decorations of groups reaching their texts, nested and through a use. */
    static const char grouped[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><text id=\"t\" x=\"10\" y=\"80\">Cape</text></defs><g font-family=\"Tinos\" "
        "font-size=\"16\" fill=\"#7a1f1f\" style=\"text-decoration: underline dashed\"><g "
        "fill=\"#1f3f5c\" text-decoration=\"line-through\"><text x=\"10\" y=\"20\" "
        "text-decoration=\"overline\">North</text><text x=\"10\" y=\"50\" "
        "text-decoration=\"none\">Cape</text></g><use href=\"#t\"/></g></svg>";
    /* Decorations skipping ink (text-decoration-skip-ink): an underline round the
     * descenders, a wavy one on a turned glyph, an overline over accents bent along a path; then
     * none inherited from the group, every line whole. */
    static const char skipping[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><path id=\"rope\" d=\"M10 90 Q100 50 190 90\"/></defs><g "
        "font-family=\"Tinos\" font-size=\"16\"><text x=\"10\" y=\"20\" "
        "text-decoration=\"underline\">gyp jog</text><text x=\"100\" y=\"20\" rotate=\"0 15\" "
        "style=\"text-decoration: underline wavy\">pq</text><text style=\"text-decoration: "
        "overline; text-decoration-skip-ink: all\"><textPath href=\"#rope\" "
        "method=\"stretch\">\u00c5bl\u00c9</textPath></text></g></svg>";
    static const char unskipped[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><path id=\"rope\" d=\"M10 90 Q100 50 190 90\"/></defs><g "
        "font-family=\"Tinos\" font-size=\"16\" style=\"text-decoration-skip-ink: none\"><text "
        "x=\"10\" y=\"20\" text-decoration=\"underline\">gyp jog</text><text x=\"100\" y=\"20\" "
        "rotate=\"0 15\" style=\"text-decoration: underline wavy\">pq</text><text "
        "style=\"text-decoration: overline\"><textPath href=\"#rope\" "
        "method=\"stretch\">\u00c5bl\u00c9</textPath></text></g></svg>";
    litryn_vector font, other;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &font));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Bold.ttf", &other));
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.verify_pages = true;
    worker.retention_allocator = litryn_allocator_system();
    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2207, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/tinos.ttf", font.data,
                                                   font.length) == LITRYN_OK &&
              litryn_editor_session_library_supply(session, "images/label.svg", first,
                                                   strlen(first)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(svg_text_equals_cold(session, &report, &policy, &font, first));
        litryn_vector before = {0};
        CHECK(litryn_editor_session_proof(session, report.revision, report.publication, true,
                                          SIZE_MAX, 64 * 1024 * 1024, false, &before) == LITRYN_OK);
        CHECK(picture_source_edit(session, "x:0.5in", "x:1in", 30, &report));
        CHECK(svg_text_equals_cold(session, &report, &policy, &font, first));
        CHECK(litryn_editor_session_library_supply(session, "images/label.svg", second,
                                                   strlen(second)) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(svg_text_equals_cold(session, &report, &policy, &font, second));
        CHECK(litryn_editor_session_library_supply(session, "images/label.svg", third,
                                                   strlen(third)) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(svg_text_equals_cold(session, &report, &policy, &font, third));
        static const char *const drawings[] = {ellipse, wider,    styled,    bent,
                                               grouped, skipping, unskipped, skipping};
        for (size_t k = 0; k < sizeof(drawings) / sizeof(drawings[0]); ++k)
        {
            const char *drawing = drawings[k];
            CHECK(litryn_editor_session_library_supply(session, "images/label.svg", drawing,
                                                       strlen(drawing)) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            CHECK(svg_text_equals_cold(session, &report, &policy, &font, drawing));
        }
        CHECK(litryn_editor_session_library_supply(session, "images/label.svg", second,
                                                   strlen(second)) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(svg_text_equals_cold(session, &report, &policy, &font, second));
        litryn_vector after = {0};
        CHECK(litryn_editor_session_proof(session, report.revision, report.publication, true,
                                          SIZE_MAX, 64 * 1024 * 1024, false, &after) == LITRYN_OK);
        CHECK(after.length != before.length || memcmp(after.data, before.data, after.length));
        litryn_vector_destroy(&before);
        litryn_vector_destroy(&after);
        /* The family no longer declared: the drawing's file is a problem at its image, which is
         * left out (LANGUAGE "Problems and their stand-ins"), as cold; declared again, it is set
         * again. */
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *family = strstr(bytes, "\"Tinos\"");
        CHECK(family);
        const litryn_editor_source_change rename = {(size_t)(family - bytes) + 1,
                                                    (size_t)(family - bytes) + 6, "Arimo", 5};
        litryn_editor_command edit = {.sequence = 31,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &rename,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        {
            litryn_editor_problem listed[4];
            const size_t count = litryn_editor_session_problems_from(session, 0, listed, 4);
            CHECK(count == 1 &&
                  listed[0].code ==
                      LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_SVG_TEXT &&
                  listed[0].from == (size_t)(strstr(bytes, "\\image") - bytes));
        }
        CHECK(picture_source_edit(session, "\"Arimo\"", "\"Tinos\"", 32, &report));
        CHECK(svg_text_equals_cold(session, &report, &policy, &font, second));
        /* Other font bytes under the declared file, the text still set: other outlines, as
         * cold, nothing kept from the face before. */
        CHECK(litryn_editor_session_proof(session, report.revision, report.publication, true,
                                          SIZE_MAX, 64 * 1024 * 1024, false, &before) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(session, "fonts/tinos.ttf", other.data,
                                                   other.length) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(svg_text_equals_cold(session, &report, &policy, &other, second));
        CHECK(litryn_editor_session_proof(session, report.revision, report.publication, true,
                                          SIZE_MAX, 64 * 1024 * 1024, false, &after) == LITRYN_OK);
        CHECK(after.length != before.length || memcmp(after.data, before.data, after.length));
        litryn_vector_destroy(&before);
        litryn_vector_destroy(&after);
        litryn_editor_session_destroy(session);
    }
    /* Every allocation of a prepare refused in turn: an error, nothing kept. */
    for (size_t fail = 1;; fail += 7)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2208, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(s, "fonts/tinos.ttf", font.data, font.length) ==
                  LITRYN_OK &&
              litryn_editor_session_library_supply(s, "images/label.svg", first, strlen(first)) ==
                  LITRYN_OK);
        memory.fail_on_attempt = memory.attempts + fail;
        litryn_live_report report;
        const litryn_result r = litryn_editor_session_prepare(s, &report);
        const bool failed = memory.attempts >= memory.fail_on_attempt;
        memory.fail_on_attempt = 0;
        CHECK(failed || (r == LITRYN_OK && report.phase == LITRYN_LIVE_READY));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (!failed)
        {
            break;
        }
    }
    litryn_vector_destroy(&font);
    litryn_vector_destroy(&other);
    puts("PASS text in a placed SVG is set in its declared face, equal to cold under edits");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(anchored_objects_follow_edits());
    SESSION_CASE(sizes_follow_their_sources());
    SESSION_CASE(drawn_shape_editing());
    SESSION_CASE(repeated_row_objects_editing());
    SESSION_CASE(nudged_object_editing());
    SESSION_CASE(no_room_before_any_leading());
    SESSION_CASE(margin_note_line_editing());
    SESSION_CASE(styled_wraps_follow_their_styles());
    SESSION_CASE(many_wraps_compose());
    SESSION_CASE(figure_pictures_follow_edits());
    SESSION_CASE(svg_text_follows_edits());
    SESSION_CASE(edge_objects_follow_edits());
    SESSION_CASE(anchored_uses_follow_edits());
    SESSION_CASE(edge_objects_in_items_follow_edits());
    SESSION_CASE(spanning_objects_follow_edits());
    SESSION_CASE(inline_object_editing());
    SESSION_CASE(artwork_use_editing());
    SESSION_CASE(beside_atoms_editing());
    SESSION_CASE(fields_in_text_editing());
    SESSION_CASE(paragraph_scopes_keep_separators());
    SESSION_CASE(figure_styles_follow_edits());
    return passed;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(figure_caption_typing());
    SESSION_CASE(captions_follow_their_figures());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--figures"))
    {
        /* Figures and anchored objects alone, as the full run also runs them. */
        const bool passed =
            sizes_follow_their_sources() && styled_wraps_follow_their_styles() &&
            figure_pictures_follow_edits() && figure_styles_follow_edits() &&
            figure_caption_typing() && captions_follow_their_figures() && artwork_use_editing() &&
            drawn_shape_editing() && repeated_row_objects_editing() && nudged_object_editing() &&
            margin_note_line_editing() && paragraph_scopes_keep_separators() &&
            beside_atoms_editing() && fields_in_text_editing() && svg_text_follows_edits();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, publication_cases, &fonts);
}
