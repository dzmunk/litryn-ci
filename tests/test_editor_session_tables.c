/* Tables: structure, breaks, spans, turned cells, cell text and its deletion, the table commands,
 * container text. */
#include "live_session_internal.h"
#include "test_editor_session.h"
#include "test_marked_commands.h"
#include "test_native_highlight.h"

static bool table_editing(void)
{
#define TABLE_SOURCE(a, b, c) \
    "\\paginate(s){Before.\n\n\\table(column-widths: [1fr, 2fr]){\\row{" a " | " b "}\n" \
    "\\row{\\cell{" c "} | ef}}\n\nAfter.}\n"
    static const char source[] = TABLE_SOURCE("ab", "cd", "");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1950, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* "Before." is logical 0 to 7, then each cell's text: ab, cd, the empty cell, ef. Down from
     * inside "ab" moves to the next line in reading order, the next cell's, "cd" (logical 9 to
     * 11), and Down again to the next row's first cell, the empty one. */
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        litryn_live_edit_target caret;
        CHECK(stop_target(session, 8, false, &caret));
        litryn_native_edit_stop from;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret.anchor,
                                          &from) == LITRYN_OK);
        litryn_native_edit_hit down;
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, caret.anchor,
                                      LITRYN_NATIVE_EDIT_DOWN, from.x, &down) == LITRYN_OK &&
              down.outcome == LITRYN_NATIVE_EDIT_CARET && down.stop.line == from.line + 1 &&
              down.stop.logical >= 9 && down.stop.logical <= 11);
        litryn_native_edit_hit next;
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, down.stop.id,
                                      LITRYN_NATIVE_EDIT_DOWN, down.stop.x, &next) == LITRYN_OK &&
              next.outcome == LITRYN_NATIVE_EDIT_CARET && next.stop.line == from.line + 2 &&
              next.stop.logical == 11);
    }
    CHECK(type_at(session, 8, 0, "X", 1));
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "cd", "")));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(type_at(session, 11, 0, "|", 2));
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "c\\|d", "")));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(type_at(session, 13, 0, "Y", 3));
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "c\\|d", "Y")));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* From the end of the first cell to the start of the second: across a `|`, refused. */
    litryn_live_edit_target from, to;
    CHECK(stop_target(session, 10, true, &from) && stop_target(session, 10, false, &to));
    from.focus = to.anchor;
    litryn_editor_command across = {.sequence = 4,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .target = from,
                                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &across, &receipt) == LITRYN_OK &&
          !receipt.update.committed);
    CHECK(bytes_are(session, TABLE_SOURCE("aXb", "c\\|d", "Y")));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* A row of bare empty cells keeps its place: one read-only line each. */
    static const char empty[] = "\\paginate(s){Before.\n\n\\table{\\row{a | b}\n\\row{ | }\n"
                                "\\row{| c}}\n\nAfter.}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1951, &policy,
                                                  empty, sizeof(empty) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef TABLE_SOURCE
    puts("PASS a table's cells are typed into in place, a | escaped, Down steps to the next "
         "cell, a selection across one refused");
    return true;
}

/* A table of 100 columns (LANGUAGE §8), a cell of its second row spanning 70 of them: a click in
 * its 66th cell finds that cell's text, Down from the 65th steps to it in reading order, and a key
 * typed there lands in that cell, each equal to a cold compile; so does a cell spanning 300 rows
 * of a table beside them. */
static bool wide_table_editing(void)
{
    static char source[4096], typed[4096];
    for (size_t k = 0; k < 2; ++k)
    {
        char *into = k ? typed : source;
        size_t n = (size_t)snprintf(into, sizeof(source),
                                    "\\style(tiny, font-size: 4pt, leading: 5pt)\n"
                                    "\\paginate(s){Before.\n\n"
                                    "\\table(cell-inset: 0pt, style: tiny){\\row{");
        for (unsigned c = 0; c < 100; ++c)
        {
            n += (size_t)snprintf(into + n, sizeof(source) - n, "%s%s", c ? " | " : "",
                                  c == 64   ? "p"
                                  : c == 65 ? (k ? "Zq" : "q")
                                            : "x");
        }
        n += (size_t)snprintf(into + n, sizeof(source) - n, "}\n\\row{\\cell(span: 70){w}");
        for (unsigned c = 70; c < 100; ++c)
        {
            n += (size_t)snprintf(into + n, sizeof(source) - n, " | y");
        }
        n += (size_t)snprintf(into + n, sizeof(source) - n, "}}\n\nAfter.}\n");
        CHECK(n < sizeof(source));
    }
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1952, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* "Before." is logical 0 to 7, then a byte a cell: the 65th cell's "p" is logical 71, the
     * 66th's "q" 72. */
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        litryn_live_edit_target p, q;
        CHECK(caret_at(session, 71, &p) && caret_at(session, 72, &q));
        litryn_native_edit_stop from, to;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, p.anchor, &from) ==
                  LITRYN_OK &&
              litryn_native_edit_stop_get(snap.interaction, geometry.identity, q.anchor, &to) ==
                  LITRYN_OK);
        CHECK(to.line == from.line + 1 && to.x > from.x);
        litryn_native_edit_hit down;
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, p.anchor,
                                      LITRYN_NATIVE_EDIT_DOWN, from.x, &down) == LITRYN_OK &&
              down.outcome == LITRYN_NATIVE_EDIT_CARET && down.stop.line == to.line &&
              down.stop.logical >= 72 && down.stop.logical <= 73);
        /* The middle of the 66th cell's text answers with a caret in it. */
        const litryn_native_edit_cell cell = test_cell(snap.interaction, q.anchor / 2);
        litryn_native_edit_hit hit;
        CHECK(litryn_native_edit_frame_point(snap.interaction, geometry.identity, cell.target,
                                             SIZE_MAX, cell.page, (cell.left + cell.right) / 2,
                                             (cell.top + cell.bottom) / 2, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical >= 72 &&
              hit.stop.logical <= 73 && hit.stop.line == to.line);
    }
    CHECK(type_at(session, 72, 0, "Z", 1));
    CHECK(bytes_are(session, typed));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    /* A cell spanning 300 rows, typed beside. */
    static char spanning[8192];
    size_t n = (size_t)snprintf(spanning, sizeof(spanning),
                                "\\style(tiny, font-size: 1pt, leading: 1.2pt)\n"
                                "\\paginate(s){Before.\n\n"
                                "\\table(cell-inset: 0pt, style: tiny){\n"
                                "\\row{\\cell(row-span: 300){R} | b}\n");
    for (unsigned r = 1; r < 300; ++r)
    {
        n += (size_t)snprintf(spanning + n, sizeof(spanning) - n, "\\row{c}\n");
    }
    n += (size_t)snprintf(spanning + n, sizeof(spanning) - n, "}\n\nAfter.}\n");
    CHECK(n < sizeof(spanning));
    memory = (test_allocator_state){0};
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1953, &policy,
                                                  spanning, n, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    /* "Before." 0 to 7, "R" 7, "b" 8, the first "c" 9: typed before it. */
    CHECK(type_at(session, 9, 0, "Z", 1));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    {
        size_t length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        const char *at = strstr(spanning, "\\row{c}");
        CHECK(length == n + 1 && !memcmp(bytes, spanning, (size_t)(at - spanning)) &&
              !memcmp(bytes + (at - spanning), "\\row{Zc}", 8));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a table of 100 columns reads, steps and types past its 64th cell, and a cell "
         "spanning 300 rows types beside it, each equal to a cold compile");
    return true;
}

/* A table's structure and paint under edits (LANGUAGE §8): Enter in a bare cell or a written
 * \cell writes a line break (a blank line in a bare cell would end no cell, and a cell's paragraphs
 * are written in Source), a bare cell's only letter deleted writes \cell{}; a paint-only Source
 * edit (a row's fill, the table's stroke, a rule) repaints as a cold open does; a paragraph added
 * before a table moves the row that then no longer fits to the next frame, equal to cold. */
static bool table_structure_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){One.\n\nTwo.\n\n"
        "\\table(cell-inset:0in,stroke:black,row-rule:black){\\row(fill:black){ab | c}\n"
        "\\row{\\cell{de} | e}}\n\nAfter.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1952, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));

    /* "One." 0-4, "Two." 4-8, then ab, c, d, e. Enter inside ab writes a line break, deleting c,
     * the second cell's only letter, writes it \\cell{} (whose empty body keeps a caret), and
     * Enter inside the written \\cell's text writes a line break: each equal to cold, undone to the
     * exact bytes. */
    static const struct
    {
        size_t from, to; /* to == from: Enter at the caret. */
        const char *before, *after;
    } edits[] = {
        {9, 9, "{ab | c}", "{a\\newline()b | c}"},
        {10, 11, "{ab | c}", "{ab | \\cell{}}"},
        {12, 12, "\\cell{de}", "\\cell{d\\newline()e}"},
    };

    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target from, to;
        litryn_editor_command c = {.sequence = 1 + 2 * k,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        if (edits[k].to == edits[k].from)
        {
            CHECK(caret_at(session, edits[k].from, &from));
        }
        else
        {
            CHECK(stop_target(session, edits[k].from, false, &from) &&
                  stop_target(session, edits[k].to, true, &to));
            from.focus = to.anchor;
            c.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
        }
        c.target = from;
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char expected[sizeof(source) + 32];
        const char *at = strstr(source, edits[k].before);
        CHECK(at);
        snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(at - source), source, edits[k].after,
                 at + strlen(edits[k].before));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_command undo = {.sequence = 2 + 2 * k,
                                      .revision = litryn_editor_session_state(session).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, source));
    }
    /* Paint alone. */
    CHECK(table_source_edit(session, "row(fill:black)", "row(fill:white)", 7, &report));
    CHECK(table_source_edit(session, "stroke:black", "stroke:white", 8, &report));
    CHECK(table_source_edit(session, "row-rule:black", "row-rule:white", 9, &report));
    /* Two more paragraphs before it: frame a has one line left, so the second row moves. */
    CHECK(table_source_edit(session, "Two.\n\n", "Two.\n\nThree.\n\nFour.\n\n", 10, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS Enter in a table cell writes a line break and a bare cell's only letter deleted "
         "writes \\cell{}; paint edits and a table moved to the next frame each equal a cold "
         "compile");
    return true;
}

static bool table_break_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\page(q,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(c,x:0.5in,y:0.25in,width:3in,height:1.5in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b,c]){One.\n\nTwo.\n\n"
        "\\table(cell-inset:0in,stroke:black,row-rule:black,header-rows:1,footer-rows:1){\n"
        "\\row(fill:black){H | h}\n\\row{a | 1}\n\\row{b | 2}\n\\row{c | 3}\n\\row{d | 4}\n"
        "\\row{e | 5}\n\\row{f | 6}\n\\row{F | f}}\n\nAfter.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1953, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_packet_round_trip(session));
    /* "One." 0-4, "Two." 4-8, H 8, h 9, a 10, 1 11, b 12, 2 13, c 14: c stands in frame b. */
    CHECK(type_at(session, 14, 0, "x", 1));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_source_edit(session, "Two.\n\n", "Two.\n\nThree.\n\n", 2, &report));
    CHECK(table_source_edit(session, "\\row{b | 2}", "\\row{b\\newline()b | 2}", 3, &report));
    CHECK(table_source_edit(session, "{H | h}", "{G | g}", 4, &report));
    CHECK(table_source_edit(session, "\\row{xc | 3}\n\\row{d | 4}\n", "", 5, &report));
    CHECK(table_source_edit(session, "Three.\n\n", "", 6, &report));
    /* The repeated rows themselves: two header rows, then no footer row, then both back. */
    CHECK(table_source_edit(session, "header-rows:1", "header-rows:2", 7, &report));
    CHECK(table_source_edit(session, "footer-rows:1", "footer-rows:0", 8, &report));
    CHECK(table_source_edit(session, "header-rows:2,footer-rows:0", "header-rows:1,footer-rows:1",
                            9, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a table breaking between rows under typing, rows moved across breaks both ways, a "
         "deeper row and a header edit, each equal to a cold compile");
    return true;
}

/* Three tables in columns of a few lines, the first with footnotes at its foot:
 * the document opens at every count of lines before the tables and of their rows. A row that
 * leaves a column leaves the column's footnote area with it, so the column it opens is planned as
 * deep as it is placed. */
static bool tables_past_a_footnoted_column(void)
{
    char text[4096];
    for (size_t shape = 0; shape < (size_t)2 * 14 * 8; ++shape)
    {
        const size_t notes = shape / (14 * 8) ? 3 : 1, before = shape / 8 % 14,
                     rows = shape % 8 + 1;
        size_t n = (size_t)snprintf(
            text, sizeof(text),
            "\\style(plain, font-family: \"Tinos\", font-size: 12pt, leading: 14pt)\n"
            "\\document(style: plain, width: 4in, height: 3in, margin: 0.25in)\n"
            "\\paginate(p, columns: 2){\nA note");
        for (size_t i = 0; i < notes; ++i)
            n += (size_t)snprintf(text + n, sizeof(text) - n, "\\footnote{Note.}");
        n += (size_t)snprintf(text + n, sizeof(text) - n, ".\n\n");
        for (size_t i = 0; i < before; ++i)
            n += (size_t)snprintf(text + n, sizeof(text) - n, "Line.\n\n");
        for (size_t table = 0; table < 3; ++table)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "\\table{");
            for (size_t i = 0; i < rows; ++i)
                n += (size_t)snprintf(text + n, sizeof(text) - n, "\\row{a | b}\n");
            n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n\nAfter.\n\n");
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n");
        CHECK(n < sizeof(text));
        test_allocator_state memory = {0};
        const litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1954, &policy,
                                                      text, n, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        const litryn_result prepared = litryn_editor_session_prepare(session, &report);
        if (prepared != LITRYN_OK || report.status != LITRYN_OK)
            fprintf(stderr, "%zu notes, %zu lines, tables of %zu rows: phase %d status %d\n", notes,
                    before, rows, (int)report.phase, (int)report.status);
        CHECK(prepared == LITRYN_OK && report.status == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS tables after a column with footnotes open at every depth: a row that leaves the "
         "column leaves its footnote area");
    return true;
}

/* The bands of the rows painted again on the pages of a session's publication, *count. */
static bool repeated_rows(litryn_editor_session *session, size_t *count)
{
    litryn_live_snapshot snap;
    litryn_inspection_view view;
    litryn_inspection_work work;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_inspection_get(snap.inspection, &view, &work) == LITRYN_OK);
    *count = 0;
    for (size_t i = 0; i < view.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        *count += r.edit_state == LITRYN_INSPECTION_EDIT_REPEATED;
    }
    return true;
}

/* A table's footer row, repeated on its first page, leaves no band there when a row further down
 * ends the table, though the page's lines stay as they are; in a session as the worker's, which
 * takes such a page from its last publication, and in one that verifies what it takes. */
static bool bands_leave_with_their_rows(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(a,width:4in,height:1.75in,margin:0.25in){\n"
        "\\table(cell-inset:0in,footer-rows:1){\n"
        "\\row{a\\newline()a | 1}\n\\row{b\\newline()b | 2}\n\\row{c\\newline()c | 3}\n"
        "\\row{d\\newline()d | 4}\n\\row{e\\newline()e | 5}\n\\row{F | f}}}\n";
    for (size_t verify = 0; verify < 2; ++verify)
    {
        test_allocator_state memory = {0};
        const litryn_live_native_policy native = worker_policy(verify != 0);
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1955, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        size_t rows = 0;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(repeated_rows(session, &rows) && rows == 2);
        CHECK(table_source_edit(session, "e | 5}", "e | 5\n\n5}", 1, &report));
        CHECK(repeated_rows(session, &rows) && !rows);
        CHECK(table_source_edit(session, "e | 5\n\n5}", "e | 5}", 2, &report));
        CHECK(repeated_rows(session, &rows) && rows == 2);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a footer row repeated no more leaves no band where it stood");
    return true;
}

/* Whether a publication draws a rule a point wide, as a table's outer ones are. */
static bool draws_rules(litryn_editor_session *session, bool *drawn)
{
    litryn_live_snapshot snap;
    litryn_vector shown = {0};
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &shown));
    *drawn = whole_find(&shown, shown.data, "stroke-width=\"0.013888889\"") != NULL;
    litryn_vector_destroy(&shown);
    return true;
}

/* A table in a footnote is set as the note's paragraphs (3418): none of its rules is drawn, and on
 * the pages the note goes on over none of its rows is painted again, as the header and footer rows
 * of one in the text are. */
static bool footnoted_tables_are_paragraphs(void)
{
    for (size_t noted = 0; noted < 2; ++noted)
    {
        char source[2048];
        size_t n = (size_t)snprintf(
            source, sizeof(source),
            "\\paginate(a,width:4in,height:3in,margin:0.5in){Words%s\\table(header-rows:1,"
            "footer-rows:1){\\row{Head | One}\n",
            noted ? "\\footnote{Its table:\n\n" : ":\n\n");
        for (size_t i = 0; i < 24; ++i)
        {
            n += (size_t)snprintf(source + n, sizeof(source) - n, "\\row{Row %zu | words}\n", i);
        }
        n += (size_t)snprintf(source + n, sizeof(source) - n, "\\row{Foot | End}}%s go on.}\n",
                              noted ? "}" : "\n\nThey");
        CHECK(n < sizeof(source));
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1954, &policy,
                                                      source, n, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        size_t rows = 0;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        bool rules = false;
        CHECK(repeated_rows(session, &rows) && (noted ? !rows : rows > 1) &&
              draws_rules(session, &rules) && rules == !noted);
        CHECK(table_source_edit(session, "Row 9 |", "Row 9x |", 1, &report));
        CHECK(repeated_rows(session, &rows) && (noted ? !rows : rows > 1) &&
              draws_rules(session, &rules) && rules == !noted);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a footnote's table draws no rule and paints none of its rows again");
    return true;
}

/* A cell spanning rows under edits (LANGUAGE §8), each equal to a cold compile: frames a and b
 * of four 18pt lines; typing in the spanning cell, a paragraph added before the table (the rows
 * spanned move together into frame b), the spanning cell made deeper than its rows (the last row
 * spanned deepens), and each undone in Source. */
static bool table_row_span_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){One.\n\n"
        "\\table(cell-inset:0in,row-rule:black){\\row{\\cell(row-span:2){Span} | x}\n\\row{y}\n"
        "\\row{p | q}}}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1954, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_packet_round_trip(session));
    /* "One." 0-4, "Span" 4-8: typed into before its S. */
    CHECK(type_at(session, 4, 0, "S", 1));
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_source_edit(session, "One.\n\n", "One.\n\nTwo.\n\nThree.\n\n", 2, &report));
    CHECK(
        table_source_edit(session, "{SSpan}", "{SSpan\\newline()more\\newline()more}", 3, &report));
    CHECK(table_source_edit(session, "\\newline()more\\newline()more", "", 4, &report));
    CHECK(table_source_edit(session, "Two.\n\nThree.\n\n", "", 5, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a cell spanning rows under typing, rows spanned moved together, the spanning cell "
         "deepened, each equal to a cold compile");
    return true;
}

/* One edit of a document: the first `from` in it made `to`. */
typedef struct row_edit
{
    const char *from, *to;
} row_edit;

/* The document composes, and again after each edit in turn as opened anew, with what stands taken
 * over; its PDF too, whose tags name a table's sections. */
static bool rows_edited(const char *source, const row_edit *edits, size_t count)
{
    test_allocator_state memory = {0};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    worker.retention_allocator = litryn_allocator_system();
    litryn_live_policy policy = session_policy();
    const litryn_live_policy anew = policy;
    policy.native = &worker;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1955, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    for (size_t k = 0; k < count; ++k)
    {
        if (!table_source_edit(session, edits[k].from, edits[k].to, k + 1, &report) ||
            !pdf_equals_cold(session, &report, &anew))
        {
            fprintf(stderr, "edit %zu of a table's rows: %s\n", k, edits[k].to);
            return false;
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* Tables edited a row at a time: a long one whose header and footer rows stand again where it
 * breaks, an object anchored after it; one whose header rows part, no column holding them both; one
 * with a row taller than its columns between blocks across them; and one with problems among its
 * rows. */
static bool table_rows_one_by_one(void)
{
#define ROWS_STYLE "\\style(basic,font-family:\"Tinos\",font-size:12pt)\n\\document(style:basic)\n"
    char source[4096];
    size_t length = (size_t)snprintf(
        source, sizeof(source), "%s",
        ROWS_STYLE "\\paginate(text,width:4in,height:4in,margin:0.5in){\nFirst.\n\n"
                   "\\table(header-rows:2,footer-rows:1,alternate-fill:(gray:20%)){"
                   "\\row{of a field | boats}\n\\row{h | i}\n");
    for (unsigned k = 0; k < 40; ++k)
    {
        length +=
            (size_t)snprintf(source + length, sizeof(source) - length, "\\row{b%u | c%u}\n", k, k);
    }
    length += (size_t)snprintf(source + length, sizeof(source) - length, "%s",
                               "\\row{f | g}\n}\n\n\\figure(anchor:bottom){\\rectangle(width:1in,"
                               "height:0.25in)\\caption{The mill.}}\n\nLast.\n}\n");
    CHECK(length < sizeof(source));
    static const row_edit edits[] = {
        /* What follows it. */
        {"height:0.25in", "height:2.5in"},
        /* The row after its header rows, then a header row: the one after that is one now. */
        {"\\row{b0 | c0}\n", ""},
        {"\\row{h | i}\n", ""},
        {"\\row{b1 | c1}\n", "\\row{h | i}\n\\row{b1 | c1}\n"},
        /* The first row is a problem, then tells the columns again. */
        {"of a field", "of\n\na field"},
        {"of\n\na field", "of a field"},
        /* Its caption between two rows: those after it are problems too. */
        {"\\row{b7 | c7}\n", "\\caption{One}\n\\row{b7 | c7}\n"},
        {"\\caption{One}\n", ""},
        /* Another footer row. */
        {"\\row{f | g}\n", "\\row{f | g}\n\\row{k | l}\n"},
        {"\\row{k | l}\n", ""},
        /* A row that is a problem, and with it there one taken out before it: every other row after
         * both has the fill. */
        {"\\row{b20 | c20}", "\\row{b20}"},
        {"\\row{b10 | c10}\n", ""},
        /* A cell spanning down. */
        {"\\row{b20}", "\\row{\\cell(row-span:3){b20} | c20}"},
        {"\\row{b21 | c21}", "\\row{c21}"},
        {"\\row{b22 | c22}", "\\row{c22}"},
        {"\\cell(row-span:3){b20}", "b20"},
        /* Its last rows. */
        {"\\row{b39 | c39}\n\\row{f | g}\n", ""},
        {"header-rows:2,footer-rows:1", "header-rows:1"},
    };
    CHECK(rows_edited(source, edits, sizeof(edits) / sizeof(*edits)));
    static const row_edit parted[] = {{"b9", "b9\\newline()x"}, {"b1", "b1\\newline()x"}};
    CHECK(rows_edited(ROWS_STYLE
                      "\\paginate(text,width:4in,height:2in,margin:0.5in){\nFirst.\n\n"
                      "\\table(header-rows:2,cell-inset:0in){\\row{A | B}\n"
                      "\\row{\\cell{a\\newline()b\\newline()c\\newline()d\\newline()e} | C}\n"
                      "\\row{b0 | c}\n\\row{b1 | c}\n\\row{b2 | c}\n\\row{b3 | c}\n"
                      "\\row{b4 | c}\n\\row{b5 | c}\n\\row{b6 | c}\n\\row{b7 | c}\n"
                      "\\row{b8 | c}\n\\row{b9 | c}\n\\row{b10 | c}\n\\row{b11 | c}\n}\n}\n",
                      parted, sizeof(parted) / sizeof(*parted)));
    static const row_edit over[] = {{"| x", "| xy"}, {"\\newline()i", ""}};
    CHECK(rows_edited(ROWS_STYLE
                      "\\paginate(text,width:4in,height:2in,margin:0.5in,columns:2){\n"
                      "\\block(span:all){Over.}\n\n"
                      "\\table{\\row{\\cell{a\\newline()b\\newline()c\\newline()d\\newline()e"
                      "\\newline()f\\newline()g\\newline()h\\newline()i} | x}}\n\n"
                      "\\block(span:all){Under.}\n}\n",
                      over, sizeof(over) / sizeof(*over)));
    /* A row split in two as high as it was: the pages after it, which begin with a row that lacks
     * a cell, hold the lines they held, and the other half of their rows has the fill. */
    static const row_edit split[] = {
        {"\\row(min-height:0.8in){a | x}\n",
         "\\row(min-height:0.4in){a | x}\n\\row(min-height:0.4in){b | x}\n"},
        {"\\row(min-height:0.4in){a | x}\n\\row(min-height:0.4in){b | x}\n",
         "\\row(min-height:0.8in){a | x}\n"}};
    CHECK(rows_edited(ROWS_STYLE "\\paginate(text,width:4in,height:4in,margin:0.5in){\nFirst.\n\n"
                                 "\\table(alternate-fill:(gray:20%)){\\row{A | B}\n"
                                 "\\row(min-height:0.8in){a | x}\n"
                                 "\\row{b0 | c}\n\\row{p0}\n\\row{b1 | c}\n\\row{p1}\n"
                                 "\\row{b2 | c}\n\\row{p2}\n\\row{b3 | c}\n\\row{p3}\n"
                                 "\\row{b4 | c}\n\\row{p4}\n\\row{b5 | c}\n\\row{p5}\n"
                                 "\\row{b6 | c}\n\\row{p6}\n\\row{b7 | c}\n\\row{p7}\n"
                                 "\\row{b8 | c}\n\\row{p8}\n\\row{b9 | c}\n\\row{p9}\n}\n}\n",
                      split, sizeof(split) / sizeof(*split)));
#undef ROWS_STYLE
    puts("PASS a table's rows put in, taken out, made problems and mended one by one, its header "
         "and footer rows among them, header rows that part, a row taller than its columns, and "
         "one split above pages that begin with a problem: "
         "each composes as opened anew, tags included");
    return true;
}

/* A spanning table under edits (LANGUAGE §8), each equal to a cold compile: in a paginate of
 * two columns a table across both, long enough to break onto a second page, its header row
 * repeated; typing in a cell, rows added before the break, the span narrowed to the columns' one
 * band and back. */
static bool table_span_editing(void)
{
    char source[4096];
    int at = snprintf(source, sizeof(source),
                      "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt,"
                      "space-before:0pt,space-after:0pt)\n"
                      "\\document(style:basic,size:a6,margin:10mm)\n"
                      "\\paginate(s,columns:2,gutter:5mm){Before.\n\n"
                      "\\table(span:all,header-rows:1){\\row{Head | Note}\n");
    for (int k = 0; k < 30; ++k)
    {
        at += snprintf(source + at, sizeof(source) - (size_t)at, "\\row{Row %d | %d}\n", k, k);
    }
    at += snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.}\n");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1955, &policy,
                                                  source, (size_t)at, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(session, &report));
    CHECK(table_packet_round_trip(session));
    CHECK(table_source_edit(session, "Row 3 | 3", "Row 3 | 3 and more", 2, &report));
    CHECK(table_source_edit(session, "\\row{Row 0 | 0}", "\\row{New | row}\n\\row{Row 0 | 0}", 3,
                            &report));
    CHECK(table_source_edit(session, "span:all,", "", 4, &report));
    CHECK(table_source_edit(session, "\\table(", "\\table(span:2,", 5, &report));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    puts("PASS a table spanning a paginate's columns under typing, added rows, its span removed "
         "and restored, each equal to a cold compile");
    return true;
}

/* Home and End from every stop of a turned cell (litryn_native_edit_line_edge): the least and
 * greatest logical positions of every stop on its page and physical line (a `\strike{}` run's
 * target among them), start and end affinity, on the same line; at least `want` turned stops. */
static bool turned_line_edges(litryn_editor_session *session, size_t want)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t turned = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) == LITRYN_OK);
        if (!cell.bent ||
            litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) != LITRYN_OK)
        {
            continue;
        }
        size_t least = SIZE_MAX, most = 0;
        for (size_t j = 0; j < geometry.count * 2; ++j)
        {
            litryn_native_edit_stop s;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, j, &s) ==
                    LITRYN_OK &&
                s.line == stop.line && s.page == stop.page)
            {
                least = s.logical < least ? s.logical : least;
                most = s.logical > most ? s.logical : most;
            }
        }
        litryn_native_edit_hit home, end;
        CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, false, &home) ==
                  LITRYN_OK &&
              home.outcome == LITRYN_NATIVE_EDIT_CARET && home.stop.line == stop.line &&
              home.stop.logical == least && !home.stop.after);
        CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, true, &end) ==
                  LITRYN_OK &&
              end.outcome == LITRYN_NATIVE_EDIT_CARET && end.stop.line == stop.line &&
              end.stop.logical == most && end.stop.after);
        ++turned;
    }
    CHECK(turned >= want);
    return true;
}

/* A turned cell (`rotation`, LANGUAGE §8) under edits, each equal to a cold compile: a table
 * breaking across two frames whose header row holds a half-turned cell, repeated in the second;
 * typing in an upright cell beside it, the turned cell's text edited in Source (a strike and an
 * underline written in it, repeated turned with it), a body cell
 * turned, the header's turn cleared and set again; then turned a quarter and three quarters up
 * the row's least height, the height changed, its text made longer, and a body cell turned a
 * quarter at the foot of a deeper row. The inspection packet round-trips. */
static bool table_turn_editing(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.5in,y:0.25in,width:3in,height:1in,inset:0in)\n"
        "  \\frame(b,x:0.5in,y:1.5in,width:3in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){One.\n\n"
        "\\table(cell-inset:0in,row-rule:black,header-rows:1){\n"
        "\\row{\\cell(rotation:180deg){Turned head} | h}\n\\row{a | 1}\n\\row{b | 2}\n"
        "\\row{c | 3}\n\\row{d | 4}\n\\row{e | 5}}\n\nAfter.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1956, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        /* "One." 0-4, "Turned head" 4-15, h 15, a 16: typed into before a. */
        CHECK(type_at(session, 16, 0, "x", 1));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        /* A strike and an underline in the turned header, repeated with it in the second frame. */
        CHECK(table_source_edit(session, "Turned head",
                                "Turned \\strike{head} over \\underline{heels}", 2, &report));
        CHECK(table_source_edit(session, "\\row{b | 2}", "\\row{b | \\cell(rotation:180deg){2}}", 3,
                                &report));
        CHECK(table_source_edit(session, "rotation:180deg){Turned", "rotation:0deg){Turned", 4,
                                &report));
        CHECK(table_source_edit(session, "rotation:0deg){Turned", "rotation:180deg){Turned", 5,
                                &report));
        CHECK(table_packet_round_trip(session));
        /* A quarter turn in a row with a least height, then three quarters, the height changed,
         * its text lengthened (its measure, never wrapped), a body cell turned a quarter beside a
         * taller cell. A quarter-turned cell is as deep as its widest line: a shorter heading,
         * since the frames are an inch tall. */
        CHECK(table_source_edit(
            session, "\\row{\\cell(rotation:180deg){Turned \\strike{head} over \\underline{heels}}",
            "\\row(min-height:0.75in){\\cell(rotation:90deg){Head}", 6, &report));
        CHECK(table_source_edit(session, "rotation:90deg){Head", "rotation:270deg){Head", 7,
                                &report));
        CHECK(table_source_edit(session, "min-height:0.75in", "min-height:0.5in", 8, &report));
        CHECK(table_source_edit(session, "{Head}", "{Head over}", 9, &report));
        CHECK(table_source_edit(
            session, "\\row{c | 3}",
            "\\row(min-height:0.25in){\\cell(rotation:90deg,vertical-align:bottom){c} "
            "| 3\\newline()4}",
            10, &report));
        CHECK(table_packet_round_trip(session));
        /* Without a least height the header row is as deep as the turned cell's widest line
         * (LANGUAGE §8): a key typed into it, or a line break, changes its measure and the
         * row's depth, equal to cold and to the complete search. "One." 0-4, "Head over" 4-13. */
        CHECK(table_source_edit(session, "\\row(min-height:0.5in){\\cell(rotation:270deg)",
                                "\\row{\\cell(rotation:270deg)", 11, &report));
        CHECK(equals_reference(session, &report));
        CHECK(type_at(session, 5, 0, "W", 12));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t typed_length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &typed_length),
                     "{HWead over}"));
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        CHECK(table_source_edit(session, "ead over}", "ead\\newline()over}", 13, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
        /* Cells turned a quarter side by side in a header row, as the Tables example sets its
         * gauges: searched exactly at their own measure, never replayed as a column's plan. */
        static const char gauges[] =
            "\\style(basic,font-family:\"Tinos\",font-size:10pt,leading:13pt)\n"
            "\\document(style:basic,size:a5,margin:18mm)\n"
            "\\paginate(g){Text before.\n\n"
            "\\table(column-widths:[1fr,14mm,14mm,14mm],header-rows:1){\n"
            "\\row(min-height:24mm){Watch | \\cell(rotation:90deg){North pier} | "
            "\\cell(rotation:90deg){Outer \\strike{wall}} | \\cell(rotation:270deg){Inner basin}}\n"
            "\\row{First | 2.1 m | 2.4 m | 1.8 m}\n"
            "\\row{Middle | 1.6 m | 1.9 m | "
            "\\cell(rotation:180deg){\\underline{off}}}}\n\nAfter.}\n";
        memory = (test_allocator_state){0};
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1957, &policy,
                                                      gauges, sizeof(gauges) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(mode || turned_line_edges(session, 20));
        /* A new pass starts from the unmeasured setup, even for the
         * quarter turns it kept. Change a width, then keep it again. */
        CHECK(table_source_edit(session, "Text before.", "Text before, longer.", 2, &report));
        CHECK(table_source_edit(session, "North pier", "North pier gate", 3, &report));
        CHECK(table_source_edit(session, "After.", "After the table.", 4, &report));
        CHECK(table_source_edit(session, "North pier gate", "Pier", 5, &report));
        CHECK(table_source_edit(session, "Text before, longer.", "Text before.", 6, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a turned cell under typing beside it, its text, its turn set by halves and quarters "
         "and cleared, its row's least height changed and removed, its measure changed by a key "
         "and a line break, each equal to a cold compile and the complete search");
    return true;
}

/* `in` with each `mark` written as `name`, into `out`; false when it does not fit. */
static bool replace_all(char *out, size_t capacity, const char *in, char mark, const char *name)
{
    size_t at = 0;
    for (; *in; ++in)
    {
        const char *piece = *in == mark ? name : (const char[2]){*in, 0};
        const size_t length = strlen(piece);
        if (at + length >= capacity)
        {
            return false;
        }
        memcpy(out + at, piece, length);
        at += length;
    }
    out[at] = 0;
    return true;
}

/* One visual edit as the hosts send it, between the stops at logical `from` (before side) and `to`
 * (after side): typing "X" at `from`, deleting the range, Enter at `from` or over the range, Strong
 * Emphasis or Strike over it (Format), a line break typed over it, or Backspace at `from` (the
 * caret's adjacent stop, as evaluated_preview.js deletionSelection sends it). Whether it committed;
 * a refusal leaves the bytes exactly as they were. */
typedef enum structure_op
{
    STRUCTURE_TYPE,
    STRUCTURE_DELETE,
    STRUCTURE_ENTER,
    STRUCTURE_ENTER_RANGE,
    STRUCTURE_STRONG,
    STRUCTURE_EMPHASIS,
    STRUCTURE_STRIKE,
    STRUCTURE_LINE_BREAK,
    STRUCTURE_BACKSPACE
} structure_op;

static bool structure_edit(litryn_editor_session *session, structure_op op, size_t from, size_t to,
                           size_t sequence, bool *committed)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char before[1024];
    CHECK(length < sizeof(before));
    memcpy(before, bytes, length);
    before[length] = 0;
    litryn_live_edit_target a, b;
    CHECK(stop_target(session, from, false, &a));
    if (op == STRUCTURE_DELETE || op == STRUCTURE_ENTER_RANGE || op == STRUCTURE_STRONG ||
        op == STRUCTURE_EMPHASIS || op == STRUCTURE_STRIKE || op == STRUCTURE_LINE_BREAK)
    {
        CHECK(stop_target(session, to, true, &b));
        a.focus = b.anchor;
    }
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = a,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    if (op == STRUCTURE_TYPE)
    {
        c.text = "X";
        c.length = 1;
    }
    else if (op == STRUCTURE_LINE_BREAK)
    {
        c.text = "\n";
        c.length = 1;
    }
    else if (op == STRUCTURE_ENTER || op == STRUCTURE_ENTER_RANGE)
    {
        c.action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
    }
    else if (op == STRUCTURE_STRONG || op == STRUCTURE_EMPHASIS || op == STRUCTURE_STRIKE)
    {
        c.kind = LITRYN_EDITOR_SET_FORMAT;
        c.format_visual = true;
        c.wrapper = op == STRUCTURE_STRONG     ? LITRYN_AUTHORED_WRAPPER_STRONG
                    : op == STRUCTURE_EMPHASIS ? LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                               : LITRYN_AUTHORED_WRAPPER_STRIKE;
        c.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    }
    else if (op == STRUCTURE_BACKSPACE)
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_adjacent(snap.interaction, geometry.identity, a.anchor, false,
                                          &hit) == LITRYN_OK);
        c.action = LITRYN_LIVE_EDIT_DELETE_BACKWARD;
        if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
        {
            c.target.focus = hit.stop.id;
        }
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    if (!*committed)
    {
        CHECK(bytes_are(session, before));
    }
    return true;
}

/* A `\quote` is a block (LANGUAGE "\quote"): its paragraphs are typed into, deleted in, broken
 * and joined, formatted and given line breaks exactly as a `\block`'s, first in its text, where
 * it stands in a Paragraph, on its own lines after other text, and last in a `\block` wrapping
 * its story's text (as the Tagged publication example writes its quote). Each edit runs on
 * `\quote` and on `\block` in the three places, with the same outcome and the same bytes but for
 * the name, and each committed one equals a cold compile. Emptying a one-paragraph quote removes
 * it, an empty paragraph in its place, as it does a block. Logical offsets are the body's own:
 * "ab cd" 0-5, "ef" 5-7. */
static bool quote_editing(void)
{
    static const struct
    {
        const char *body; /* `@` stands for the command's name. */
        structure_op op;
        size_t from, to;
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {"\\@{ab cd}", STRUCTURE_TYPE, 1, 1, "\\@{aXb cd}"},
        {"\\@{ab cd}", STRUCTURE_DELETE, 1, 2, "\\@{a cd}"},
        {"\\@{ab cd}", STRUCTURE_ENTER, 1, 1, "\\@{a\n\nb cd}"},
        {"\\@{ab cd}", STRUCTURE_ENTER_RANGE, 1, 2, "\\@{a\n\n\\space()cd}"},
        {"\\@{ab cd}", STRUCTURE_STRONG, 0, 2, "\\@{\\strong{ab} cd}"},
        {"\\@{ab cd}", STRUCTURE_LINE_BREAK, 1, 2, "\\@{a\\newline\\space()cd}"},
        {"\\@{ab cd}", STRUCTURE_DELETE, 0, 5, "\\@{}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_DELETE, 1, 2, "\\@{a cd\n\nef}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_DELETE, 0, 5, "\\@{\\blankline\n\nef}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_BACKSPACE, 5, 5, "\\@{ab cdef}"},
        {"\\@{ab cd\n\nef}", STRUCTURE_STRONG, 5, 7, "\\@{ab cd\n\n\\strong{ef}}"},
    };

    /* First in its text, on its own lines after a paragraph, and last in a \\block wrapping a
     * story's text, as the Tagged publication example writes its quote. */
    static const char *const shapes[3] = {"\\paginate(s){", "\\paginate(s){Before.\n\n",
                                          "\\paginate(s){\\block(align:start){Before.\n\n"};
    static const char *const ends[3] = {"\n\nAfter.}\n", "\n\nAfter.}\n", "\n}}\n"};
    static const char *const names[2] = {"quote", "block"};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        bool outcome[6];
        for (size_t run = 0; run < 6; ++run)
        {
            const size_t shape = run / 2;
            char body[128], expected_body[128], source[512], expected[512];
            CHECK(replace_all(body, sizeof(body), rows[row].body, '@', names[run % 2]) &&
                  replace_all(expected_body, sizeof(expected_body),
                              rows[row].expected ? rows[row].expected : rows[row].body, '@',
                              names[run % 2]));
            snprintf(source, sizeof(source), "%s%s%s", shapes[shape], body, ends[shape]);
            snprintf(expected, sizeof(expected), "%s%s%s", shapes[shape], expected_body,
                     ends[shape]);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1995,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            const size_t shift = shape ? 7 : 0; /* "Before." */
            bool committed;
            CHECK(structure_edit(session, rows[row].op, rows[row].from + shift,
                                 rows[row].to + shift, 1, &committed));
            outcome[run] = committed;
            if (committed != (rows[row].expected != NULL) || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "quote editing: row %zu run %zu %s: %.*s\n", row, run,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        for (size_t run = 1; run < 6; ++run)
        {
            CHECK(outcome[run] == outcome[0]);
        }
    }
    puts("PASS a quote is typed into, deleted in, broken, joined and formatted as a block is, "
         "first in its text and on its own lines, each equal to cold");
    return true;
}

/* Text in a container (LANGUAGE §8) edits as it does wherever the container is written: first
 * in its text, where it stands in a Paragraph, or on its own lines after other text, a standalone
 * construct, its rows, items and caption in a line of their own or not. In a table's bare cell
 * and a written \\cell, a list item (one paragraph or two), a figure's caption and a table's, each
 * edit (a letter typed, one deleted, Strong, Emphasis and Strike over a word, a line break typed
 * over a letter) commits in both places with the same bytes, each equal to a cold compile. `@`
 * stands for the text "ab cd", logical `base` onwards (a list marker takes three, a caption's
 * label its own). */
static bool container_text_editing(void)
{
#define DOT_ART "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))}\n"

    static const struct
    {
        const char *body;
        size_t base;
    } bodies[] = {
        {"\\table{\\row{@ | ef}\n\\row{\\cell{gh} | i}}", 0},
        {"\\table{\n\\row{@ | ef}\n\\row{\\cell{gh} | i}\n}", 0},
        {"\\table{\\row{\\cell{@} | ef}}", 0},
        {"\\list{\\item{@}\\item{ef}}", 3},
        {"\\list{\n\\item{@}\n\\item{ef}\n}", 3},
        {"\\list{\\item{@\n\nef}}", 3},
        {"\\figure{\\group(width:1in,height:1in){\\dot}\n\\caption{@}}", 10},
        {"\\figure{\n\\group(width:1in,height:1in){\\dot}\n\\caption{@}\n}", 10},
        {"\\table{\n\\caption{@}\n\\row{x | y}\n}", 9},
    };

    static const struct
    {
        structure_op op;
        size_t from, to;
        const char *text; /* What "ab cd" becomes. */
    } edits[] = {
        {STRUCTURE_TYPE, 1, 1, "aXb cd"},
        {STRUCTURE_DELETE, 1, 2, "a cd"},
        {STRUCTURE_STRONG, 0, 2, "\\strong{ab} cd"},
        {STRUCTURE_EMPHASIS, 3, 5, "ab \\emph{cd}"},
        {STRUCTURE_STRIKE, 0, 2, "\\strike{ab} cd"},
        {STRUCTURE_LINE_BREAK, 1, 2, "a\\newline\\space()cd"},
    };

    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t k = 0; k < sizeof(bodies) / sizeof(*bodies); ++k)
    {
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            for (size_t shape = 0; shape < 2; ++shape)
            {
                char body[256], expected_body[256], source[512], expected[512];
                CHECK(replace_all(body, sizeof(body), bodies[k].body, '@', "ab cd") &&
                      replace_all(expected_body, sizeof(expected_body), bodies[k].body, '@',
                                  edits[e].text));
                snprintf(source, sizeof(source), DOT_ART "%s%s\n\nAfter.}\n", shapes[shape], body);
                snprintf(expected, sizeof(expected), DOT_ART "%s%s\n\nAfter.}\n", shapes[shape],
                         expected_body);
                litryn_editor_session *session;
                CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1996,
                                                              &policy, source, strlen(source), NULL,
                                                              0, NULL, &session) == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
                const size_t at = bodies[k].base + (shape ? 7 : 0);
                bool committed;
                CHECK(structure_edit(session, edits[e].op, at + edits[e].from, at + edits[e].to, 1,
                                     &committed));
                if (!committed || !bytes_are(session, expected))
                {
                    size_t length = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "container text: body %zu edit %zu shape %zu %s: %.*s\n", k, e,
                            shape, committed ? "committed" : "refused", (int)length,
                            (const char *)bytes);
                    CHECK(false);
                }
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }
#undef DOT_ART
    puts("PASS text in a cell, an item and a caption is typed, deleted, formatted and broken alike "
         "in a Paragraph and on its own lines, each equal to cold");
    return true;
}

/* Enter in a table's cell (LANGUAGE "Tables") writes a line break, `\\newline()`, at the caret as
 * over a selection, in a bare cell and a written one, wherever the table is written; Enter from one
 * cell into another refuses, named. A bare cell's last letter deleted writes the cell `\\cell{}`,
 * whose empty body keeps a caret: a letter typed there goes into it, each equal to cold, and Undo
 * restores the exact bytes. Logical offsets are the table's own: "ab cd" 0-5, "ef" 5-7, "gh" 7-9,
 * "p" 9-10. */
/* A cell's paragraphs that neither open nor close it (LANGUAGE "Tables"), upright beside a deeper
 * first cell, a list's items and the paragraph after them in a later cell, and a quarter turn's
 * middle paragraph: typed into, the first cell made shallower and deeper, each equal to cold, as
 * the session's default and with the worker's plans, sections and pages reused and verified. */
static bool cell_interior_paragraphs(void)
{
    static const char source[] =
        "\\paginate(s,width:4in,height:4in,margin:0.25in){Lead.\n\n"
        "\\table{\\row{\\cell{a\n\nb\n\nc} | \\cell{One\n\nTwo\n\nThree}}\n"
        "\\row{x | \\cell{\\list{\\item{First}\n\\item{Second}}\n\nAfter list}}\n"
        "\\row{\\cell(rotation:90deg){Up\n\nMid\n\nTop} | y}}\n\nEnd.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2011, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        size_t length = 0;
        /* "Lead." 0-5, a 5, b 6, c 7, "One" 8-11, "Two" 11-14: typed into before its "o". */
        CHECK(type_at(session, 13, 0, "w", 1));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length), "{One\n\nTwwo"));
        CHECK(equals_cold(session, &report));
        CHECK(table_source_edit(session, "\n\nc}", "}", 2, &report));
        CHECK(table_source_edit(session, "a\n\nb}", "a\n\nb\n\nc\n\nd\n\ne}", 3, &report));
        CHECK(table_source_edit(session, "After list}", "After the list, longer}", 4, &report));
        CHECK(
            table_source_edit(session, "{Up\n\nMid\n\nTop}", "{Up\n\nMiddle\n\nTop}", 5, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a cell's middle paragraphs, a list's in a later cell and a quarter turn's, typed "
         "into and beside a first cell made shallower and deeper, each equal to cold, plain and "
         "with plan, section and page reuse verified");
    return true;
}

static bool text_stop(const litryn_native_edit *edit, size_t stop)
{
    litryn_native_edit_cell cell;
    return litryn_native_edit_read_cell(edit, stop / 2, &cell) == LITRYN_OK &&
           cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER;
}

/* Right from the text's first caret place to its last, then Left back (EDITING "Keyboard
 * navigation"): the logical offsets passed, each step one place. An offset twice running is one
 * paragraph's or cell's end and the next one's start, two places on two lines of text, which a
 * selection spans with no cell of text in it; the edges of two Texts in one paragraph are one. */
static bool caret_walk(const char *source, const char *places)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1950, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    litryn_live_edit_target first;
    CHECK(stop_target(session, 0, false, &first));
    const size_t count = strlen(places);
    size_t stop = first.anchor;
    for (size_t pass = 0; pass < 2; ++pass)
    {
        char walked[64];
        size_t n = 0;
        for (;;)
        {
            litryn_native_edit_stop at;
            litryn_native_edit_hit hit;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, stop, &at) ==
                      LITRYN_OK &&
                  n + 1 < sizeof(walked) && at.logical < 10);
            walked[n++] = (char)('0' + at.logical);
            CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, stop,
                                          pass ? LITRYN_NATIVE_EDIT_LEFT : LITRYN_NATIVE_EDIT_RIGHT,
                                          0, &hit) == LITRYN_OK);
            if (hit.outcome != LITRYN_NATIVE_EDIT_CARET)
            {
                break;
            }
            if (hit.stop.logical == at.logical && hit.stop.after != at.after &&
                text_stop(snap.interaction, stop) && text_stop(snap.interaction, hit.stop.id))
            {
                CHECK(hit.stop.target != at.target && hit.stop.line != at.line &&
                      test_highlight_is(snap.interaction, geometry.identity, stop, hit.stop.id,
                                        NULL, 0));
            }
            stop = hit.stop.id;
        }
        walked[n] = 0;
        bool same = n == count;
        for (size_t i = 0; same && i < n; ++i)
        {
            same = walked[i] == places[pass ? n - 1 - i : i];
        }
        if (!same)
        {
            fprintf(stderr, "%s of %s walked %s, not %s\n", pass ? "Left" : "Right", source, walked,
                    places);
            CHECK(false);
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* Ctrl+Right from the text's first caret place until it stays, or Ctrl+Left from its last: the
 * logical offsets passed, as caret_walk writes them. */
static bool word_walk(const char *source, bool forward, const char *places)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1953, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK &&
          litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY &&
          litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    litryn_live_edit_target start;
    CHECK(stop_target(session, (size_t)(places[0] - '0'), !forward, &start));
    char walked[64];
    size_t n = 0;
    for (size_t stop = start.anchor;;)
    {
        litryn_native_edit_stop at;
        litryn_native_edit_hit hit;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, stop, &at) ==
                  LITRYN_OK &&
              n + 1 < sizeof(walked) && at.logical < 10);
        walked[n++] = (char)('0' + at.logical);
        CHECK(litryn_native_edit_word_move(snap.interaction, geometry.identity, stop,
                                           forward ? LITRYN_NATIVE_EDIT_WORD_FORWARD
                                                   : LITRYN_NATIVE_EDIT_WORD_BACKWARD,
                                           &hit) == LITRYN_OK);
        if (hit.outcome != LITRYN_NATIVE_EDIT_CARET)
        {
            CHECK(hit.outcome == LITRYN_NATIVE_EDIT_NONE);
            break;
        }
        stop = hit.stop.id;
    }
    walked[n] = 0;
    if (strcmp(walked, places))
    {
        fprintf(stderr, "Ctrl+%s of %s walked %s, not %s\n", forward ? "Right" : "Left", source,
                walked, places);
        CHECK(false);
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

static bool word_moves_cross_paragraphs(void)
{
    static const struct
    {
        const char *source, *right, *left;
    } walks[] = {
        {"\\paginate(s){\\table{\\row{ab cd | ef}}}\n", "02557", "7530"},
        {"\\paginate(s){\\table{\\row{ab | \\cell{} | cd}}}\n", "02224", "4220"},
        {"\\paginate(s){\\heading{ab cd}\n\nef\n}\n", "02557", "7530"},
        {"\\paginate(s){ab\n\n\\blankline\n\ncd\n}\n", "02224", "4220"},
        /* A space after the last word: the paragraph's end is a place after it. */
        {"\\paginate(s){ab\\space()\n\ncd\n}\n", "02335", "530"},
        /* A paragraph's Texts are passed through: a word's end and start in each. */
        {"\\paginate(s){ab\\strong{cd} ef\n}\n", "0247", "7520"},
        {"\\paginate(s){ab \\strong{cd}\n\n\\emph{ef}\n}\n", "02557", "7530"},
        /* An empty line inside a paragraph, whichever Text its breaks are in. */
        {"\\paginate(s){ab\\newline()\\newline()cd\n}\n", "0236", "6430"},
        {"\\paginate(s){\\strong{ab}\\newline()\\newline()\\emph{cd}\n}\n", "0236", "6430"},
        {"\\paginate(s){ab\\newline()\\newline()\\space()\n}\n", "0235", "530"},
        {"\\paginate(s){ab\\newline()\n\ncd\n}\n", "02335", "5330"},
        {"\\paginate(s){ab\n\n\\newline()cd\n}\n", "0225", "5320"},
    };

    for (size_t i = 0; i < sizeof(walks) / sizeof(*walks); ++i)
    {
        CHECK(word_walk(walks[i].source, true, walks[i].right));
        CHECK(word_walk(walks[i].source, false, walks[i].left));
    }
    puts("PASS Ctrl+Right at a paragraph's or cell's end goes on to the next one's start, and "
         "Ctrl+Left at a start to the last word before it, an empty one between them or an empty "
         "line inside one its own place");
    return true;
}

static bool paragraph_edges_are_places(void)
{
#define ROWS(rows) "\\paginate(s){\\table{" rows "}}\n"

    static const struct
    {
        const char *source, *places;
    } walks[] = {
        {ROWS("\\row{ab | cd}\n\\row{ef | gh}"), "012234456678"},
        {ROWS("\\row{ab\\space() | cd}"), "0123345"},
        {ROWS("\\row{ab | \\strong{cd}}"), "012234"},
        {ROWS("\\row{\\strong{ab} | cd}"), "012234"},
        {ROWS("\\row{ab | \\cell{} | cd}"), "0122234"},
        {"\\paginate(s){ab\n\ncd\n}\n", "012234"},
        {"\\paginate(s){\\heading{ab}\n\ncd\n}\n", "012234"},
        {"\\paginate(s){ab\n\n\\quote{cd}\n\nef\n}\n", "012234456"},
        {"\\paginate(s){ab\n\n\\strong{cd}ef\n}\n", "01223456"},
        /* One paragraph's Texts, and its hard break: one step each. */
        {"\\paginate(s){ab\\strong{cd}ef\n}\n", "0123456"},
        {"\\paginate(s){ab\\newline()cd\n}\n", "012345"},
    };

#undef ROWS
    for (size_t i = 0; i < sizeof(walks) / sizeof(*walks); ++i)
    {
        CHECK(caret_walk(walks[i].source, walks[i].places));
    }
    /* Edits at an edge's two sides, and over the selection from one to the other: a letter goes
     * into the cell or paragraph its place is in, and deleting the selection joins two paragraphs,
     * as Delete at the first one's end does, and leaves two cells as they are. */
#define CELLS(first, second) "\\paginate(s){\\table{\\row{" first " | " second "}}}\n"
#define LINES(text) "\\paginate(s){" text "\n}\n"

    static const struct
    {
        const char *source, *text, *expected;
        bool from_after, to_after;
    } edits[] = {
        {CELLS("ab", "cd"), "X", CELLS("abX", "cd"), true, true},
        {CELLS("ab", "cd"), "X", CELLS("ab", "Xcd"), false, false},
        {CELLS("ab", "cd"), "X", CELLS("abX", "cd"), true, false},
        {CELLS("ab", "cd"), "", NULL, true, false},
        {LINES("ab\n\ncd"), "X", LINES("abX\n\ncd"), true, true},
        {LINES("ab\n\ncd"), "X", LINES("ab\n\nXcd"), false, false},
        {LINES("ab\n\ncd"), "X", LINES("abXcd"), true, false},
        {LINES("ab\n\ncd"), "", LINES("abcd"), true, false},
        {LINES("\\heading{ab}\n\ncd"), "", LINES("\\heading{abcd}"), true, false},
    };

#undef CELLS
#undef LINES
    /* Each selection's deletion, and Delete at its first place: the same bytes. */
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        if (*edits[i].text || edits[i].from_after == edits[i].to_after)
        {
            continue;
        }
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        litryn_live_report report;
        litryn_live_edit_target caret;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1954, &policy,
                                                      edits[i].source, strlen(edits[i].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              stop_target(session, 2, true, &caret));
        bool committed;
        CHECK(key_delete(session, caret, true, 1, &committed));
        CHECK(bytes_are(session, edits[i].expected ? edits[i].expected : edits[i].source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1951, &policy,
                                                      edits[i].source, strlen(edits[i].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, 2, edits[i].from_after, 2, edits[i].to_after, edits[i].text,
                         false, 1, &committed) &&
              committed == (edits[i].expected != NULL));
        CHECK(bytes_are(session, committed ? edits[i].expected : edits[i].source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A soft wrap where a format starts: Right over the space stands at the next line's start, in
     * the format, not at the end of the line it leaves. */
    {
        static const char source[] =
            "\\paginate(s,width:1.1in,margin:0.2in){abcdef \\strong{ghijkl} mn\n}\n";
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        litryn_live_report report;
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        litryn_live_edit_target caret;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1952, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK &&
              litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              stop_target(session, 6, true, &caret) &&
              litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, caret.anchor,
                                      LITRYN_NATIVE_EDIT_RIGHT, 0, &hit) == LITRYN_OK &&
              hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == 7 && !hit.stop.after &&
              hit.stop.line == 1 && hit.stop.target != caret.target);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a cell's, row's, paragraph's, heading's and quote's end and the next one's start "
         "are two caret places, one step apart both ways, typed at on their own sides; a "
         "format's edge is one");
    return true;
}

static bool cell_enter_and_empty(void)
{
#define CELLS2(a, b, c, d) "\\table{\\row{" a " | " b "}\n\\row{\\cell{" c "} | " d "}}"
    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t shape = 0; shape < 2; ++shape)
    {
        char source[512], expected[512];
        snprintf(source, sizeof(source), "%s" CELLS2("ab cd", "ef", "gh", "p") "\n\nAfter.}\n",
                 shapes[shape]);
        const size_t at = shift[shape];

        static const struct
        {
            size_t from;
            const char *expected;
        } carets[] = {
            {2, CELLS2("ab\\newline\\space()cd", "ef", "gh", "p")},
            {8, CELLS2("ab cd", "ef", "g\\newline()h", "p")},
        };

        for (size_t k = 0; k < sizeof(carets) / sizeof(*carets); ++k)
        {
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1998,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            CHECK(structure_edit(session, STRUCTURE_ENTER, at + carets[k].from, 0, 1, &committed));
            snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                     carets[k].expected);
            if (!committed || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "cell enter: %zu shape %zu %s: %.*s\n", k, shape,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        /* "p" deleted, then "q" typed at the caret the edit left, in the empty written cell. */
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1999, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, at + 9, false, at + 10, true, "", false, 1, &committed) &&
              committed);
        snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                 CELLS2("ab cd", "ef", "gh", "\\cell{}"));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(type_at(session, at + 9, 0, "q", 2));
        snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                 CELLS2("ab cd", "ef", "gh", "\\cell{q}"));
        CHECK(bytes_are(session, expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        for (size_t step = 0; step < 2; ++step)
        {
            litryn_editor_command undo = {.sequence = 3 + step,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef CELLS2
    puts("PASS Enter in a cell writes a line break at the caret and over a selection; a bare cell "
         "emptied is written \\cell{} and typed into again, each equal to cold, Undo exact");
    return true;
}

/* Cell text deletes like story text (LANGUAGE §8) wherever its table is written: first in its
 * text, where it stands in a Paragraph, or on its own lines after other text, a standalone
 * construct. Each edit runs on both shapes with the same outcome and the same bytes, and each
 * committed one equals a cold compile. A range over a `|`, a written cell's braces or a row's end
 * clears each cell's part, as does a range from the text before the table into a cell. Logical
 * offsets are the table's own: "ab cd" 0-5,
 * "ef" 5-7, "gh" 7-9, "i" 9, "jk" 10-12, "l" 12, "m" 13, "no" 14-16, "p" 16. */
static bool table_cell_deletion(void)
{
#define CELLS(a, b, c, d, e, f) \
    "\\table{\\row{" a " | " b "}\n\\row{\\cell{" c "} | " d "}\n\\row{\\cell{" e "} | " f "}}"
#define TABLE CELLS("ab cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")

    static const struct
    {
        size_t from, to;      /* From `from`'s before side to `to`'s after side. */
        bool from_after;      /* A range from a stop's after side: across an edge. */
        const char *text;     /* The replacement; NULL: Enter over the range. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {1, 2, false, "", CELLS("a cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {0, 3, false, "", CELLS("cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {6, 7, false, "", CELLS("ab cd", "e", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {7, 8, false, "", CELLS("ab cd", "ef", "h", "i\\strong{jk}l", "m\n\nno", "p")},
        {9, 11, false, "", CELLS("ab cd", "ef", "gh", "\\strong{k}l", "m\n\nno", "p")},
        {11, 13, false, "", CELLS("ab cd", "ef", "gh", "i\\strong{j}", "m\n\nno", "p")},
        {14, 15, false, "", CELLS("ab cd", "ef", "gh", "i\\strong{jk}l", "m\n\no", "p")},
        {1, 2, false, "|", CELLS("a\\| cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {1, 2, false, "XY", CELLS("aXY cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        /* Letters on both sides of a `|`, of a row's end and of a written cell's brace and `|`:
         * each cell's part cleared (EDITING "Clearing cells"; Backspace and Delete at cells'
         * edges: table_row_lines_deletion). */
        {4, 6, false, "", CELLS("ab c", "f", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {6, 8, false, "", CELLS("ab cd", "e", "h", "i\\strong{jk}l", "m\n\nno", "p")},
        {8, 10, false, "", CELLS("ab cd", "ef", "g", "\\strong{jk}l", "m\n\nno", "p")},
        /* Enter over a selection in a bare cell and in a written one writes a line break, as one
         * typed there; the last letter of a bare cell deleted writes it `\cell{}`. */
        {1, 2, false, NULL,
         CELLS("a\\newline\\space()cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
        {7, 8, false, NULL, CELLS("ab cd", "ef", "\\newline()h", "i\\strong{jk}l", "m\n\nno", "p")},
        {16, 17, false, "", CELLS("ab cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "\\cell{}")},
    };

    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        bool outcome[2];
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[512], expected[512];
            snprintf(source, sizeof(source), "%s" TABLE "\n\nAfter.}\n", shapes[shape]);
            snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                     rows[row].expected ? rows[row].expected : TABLE);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1990,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            CHECK(range_edit(session, rows[row].from + shift[shape], rows[row].from_after,
                             rows[row].to + shift[shape], !rows[row].from_after,
                             rows[row].text ? rows[row].text : "", !rows[row].text, 1, &committed));
            outcome[shape] = committed;
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "table cell deletion: row %zu shape %zu %s\n", row, shape,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            if (!bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "table cell deletion: row %zu shape %zu wrote %.*s\n", row, shape,
                        (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
        CHECK(outcome[0] == outcome[1]);
    }
    /* On its own lines after "Before." (0-7): Backspace at the first cell's start, and Delete at
     * the last cell's end before "After." (24): nothing committed, the bytes kept; the keys at a
     * cell's edge do nothing, as in Word. A range from that text into the first cell commits. */
    {
        static const char source[] = "\\paginate(s){Before.\n\n" TABLE "\n\nAfter.}\n";
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1992, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Backspace at "ef"'s start (12), as the editor sends it at a paragraph's edge (a
         * collapsed DELETE_BACKWARD), Delete at "ab cd"'s end and at "ef"'s, before the next row:
         * nothing done, as in Word, the bytes kept, the same answer sent again under its
         * sequence. A selection from "d" to "e" clears each cell's part, and Enter over it writes
         * a line break in the first (EDITING "Clearing cells"), each equal to cold, Undo exact. */
        {
            static const struct
            {
                size_t at;
                bool after;
                litryn_live_edit_action action;
            } keys[] = {{12, false, LITRYN_LIVE_EDIT_DELETE_BACKWARD},
                        {12, true, LITRYN_LIVE_EDIT_DELETE_FORWARD},
                        {14, true, LITRYN_LIVE_EDIT_DELETE_FORWARD}};

            litryn_live_edit_target a;
            litryn_editor_receipt receipt;
            /* The editor sends a collapsed Backspace there: no stop is adjacent across a cell's
             * edge (evaluated_preview.js deletionSelection). */
            {
                litryn_live_snapshot snap;
                litryn_native_edit_view geometry;
                litryn_native_edit_hit hit;
                CHECK(stop_target(session, 12, false, &a) &&
                      litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                      litryn_native_edit_adjacent(snap.interaction, geometry.identity, a.anchor,
                                                  false, &hit) == LITRYN_OK &&
                      hit.outcome != LITRYN_NATIVE_EDIT_CARET);
            }
            for (size_t k = 0; k < sizeof(keys) / sizeof(*keys); ++k)
            {
                CHECK(stop_target(session, keys[k].at, keys[k].after, &a));
                litryn_editor_command key = {.sequence = 10 + k,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = a,
                                             .action = keys[k].action};
                CHECK(litryn_editor_session_execute(session, &key, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && !receipt.update.committed &&
                      receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_NONE);
                CHECK(bytes_are(session, source));
                litryn_editor_receipt again;
                CHECK(litryn_editor_session_execute(session, &key, &again) == LITRYN_OK &&
                      again.replayed && again.status == receipt.status && !again.update.committed &&
                      again.edit_refusal == receipt.edit_refusal);
            }

            static const struct
            {
                bool enter;
                const char *expected;
            } cleared[] = {
                {false, CELLS("ab c", "f", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
                {true, CELLS("ab c\\newline", "f", "gh", "i\\strong{jk}l", "m\n\nno", "p")},
            };

            for (size_t k = 0; k < sizeof(cleared) / sizeof(*cleared); ++k)
            {
                char expected[512];
                snprintf(expected, sizeof(expected), "\\paginate(s){Before.\n\n%s\n\nAfter.}\n",
                         cleared[k].expected);
                bool done = false;
                CHECK(range_edit(session, 11, false, 13, true, "", cleared[k].enter, 20 + 2 * k,
                                 &done) &&
                      done);
                if (!bytes_are(session, expected))
                {
                    size_t length = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "cells cleared %zu wrote %.*s\n", k, (int)length,
                            (const char *)bytes);
                    CHECK(false);
                }
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                const litryn_editor_command undo = {
                    .sequence = 21 + 2 * k,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, source));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
            }
        }
        bool committed = true;
        CHECK(range_edit(session, 7, true, 7, false, "", false, 31, &committed) && !committed);
        CHECK(range_edit(session, 24, true, 24, false, "", false, 32, &committed) && !committed);
        litryn_live_edit_target caret;
        CHECK(stop_target(session, 12, false, &caret));
        litryn_editor_command c = {.sequence = 33,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              !(receipt.status == LITRYN_OK && receipt.update.committed));
        CHECK(bytes_are(session, source));
        /* A range from "fore." into the first cell's "ab" deletes the text and clears the cell's
         * part (EDITING "Clearing cells"), equal to cold, Undo exact. */
        CHECK(range_edit(session, 3, false, 9, true, "", false, 34, &committed) && committed);
        CHECK(bytes_are(session, "\\paginate(s){Bef\n\n" CELLS("cd", "ef", "gh", "i\\strong{jk}l",
                                                               "m\n\nno", "p") "\n\nAfter.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        const litryn_editor_command undo = {.sequence = 35,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* Strong over "ab" of the first cell (Format → Strong) writes its wrapper in the cell alike in
     * both shapes, equal to cold (container_text_editing holds the other containers). */
    for (size_t shape = 0; shape < 2; ++shape)
    {
        char source[512];
        snprintf(source, sizeof(source), "%s" TABLE "\n\nAfter.}\n", shapes[shape]);
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1994, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target a, b;
        CHECK(stop_target(session, shift[shape], false, &a) &&
              stop_target(session, shift[shape] + 2, true, &b));
        a.focus = b.anchor;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_SET_FORMAT,
                                   .format_visual = true,
                                   .target = a,
                                   .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                   .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON};
        litryn_editor_receipt receipt;
        litryn_result rr = litryn_editor_session_execute(session, &c, &receipt);
        CHECK(rr == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
        char strong[512];
        snprintf(strong, sizeof(strong), "%s%s\n\nAfter.}\n", shapes[shape],
                 CELLS("\\strong{ab} cd", "ef", "gh", "i\\strong{jk}l", "m\n\nno", "p"));
        CHECK(bytes_are(session, strong));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A list written on its own lines after a paragraph: its items' text deletes as a list's
     * first in its text does. The marker takes three logical bytes: "ab cd" 10-15. */
    {
        static const char source[] = "\\paginate(s){Before.\n\n\\list{\\item{ab cd}\\item{ef}}\n"
                                     "\nAfter.}\n";
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1993, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        bool committed = false;
        CHECK(range_edit(session, 11, false, 12, true, "", false, 1, &committed) && committed);
        CHECK(bytes_are(session, "\\paginate(s){Before.\n\n\\list{\\item{a cd}\\item{ef}}\n"
                                 "\nAfter.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef TABLE
#undef CELLS
    puts("PASS table cell text deletes alike first in its text and on its own lines, each equal "
         "to cold; ranges over a cell's edge refuse; Enter writes a line break, an emptied bare "
         "cell \\cell{}");
    return true;
}

/* Line breaks in turned cells (LANGUAGE §8), turned a quarter, half over and three quarters, as
 * the session's default and as the worker runs it (plans, sections and pages reused and verified):
 * Enter inside the text writes `\newline`, the edit index's packet round-trips, Backspace at the
 * next line's start takes the break back, and Enter at the text's end writes one too, each equal
 * to cold. The empty turned line that last opens takes the caret, turned as the line before it,
 * and a key typed there lands, equal to cold; Backspace there refuses, as in an upright cell.
 * Logical offsets: "ab cd" 0-5. */
static bool turned_cell_breaks(void)
{
    static const char *const turns[3] = {"90deg", "180deg", "270deg"};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t run = 0; run < 6; ++run)
    {
        case_line = (int)run;
        bool committed = false;
        char source[256];
        snprintf(source, sizeof(source),
                 "\\paginate(s){\\table{\\row{\\cell(rotation:%s){ab cd} | x}}\n\nAfter.}\n",
                 turns[run % 3]);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (run >= 3)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2010, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t length = 0;
        const char *bytes;
        /* Enter between "ab" and " cd". */
        litryn_live_edit_target at;
        CHECK(stop_target(session, 2, false, &at));
        litryn_editor_command enter = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "{ab\\newline\\space()cd}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        /* The caret that edit left stands on the next line, where a key lands. */
        litryn_live_edit_target caret;
        CHECK(settled_caret(session, &caret));
        litryn_editor_command key = {.sequence = 2,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .target = caret,
                                     .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                     .text = "K",
                                     .length = 1};
        CHECK(litryn_editor_session_execute(session, &key, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "{ab\\newline()K\\space()cd}") ||
              strstr(bytes, "{ab\\newline\\space()Kcd}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(structure_edit(session, STRUCTURE_BACKSPACE, 4, 4, 3, &committed) && committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        /* A K typed straight after the break brought the `{}` that ends its name; it stays. */
        CHECK(strstr(bytes, "{ab\\newline()\\space()cd}") ||
              strstr(bytes, "{ab\\newline\\space()cd}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Backspace before the next line's space takes the break back. */
        CHECK(structure_edit(session, STRUCTURE_BACKSPACE, 3, 3, 4, &committed) && committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(!strstr(bytes, "\\newline"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Enter at the text's end, then a key at the caret that edit left, on the empty line. */
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t last = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.target == at.target && stop.logical > last)
            {
                last = stop.logical;
            }
        }
        CHECK(stop_target(session, last, true, &at));
        enter.sequence = 5;
        enter.revision = litryn_editor_session_state(session).revision;
        enter.target = at;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "cd\\newline}"));
        CHECK(table_packet_round_trip(session));
        /* The empty turned line it opens holds the caret that edit left, turned as the line
         * before it is (its hard-line cell bent), and the next key lands there. */
        CHECK(settled_caret(session, &caret));
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        {
            /* A stop's cell is its id halved (litryn_native_edit_stop_ends). */
            const size_t at_cell = (size_t)caret.anchor / 2;
            litryn_native_edit_cell cell;
            CHECK(litryn_native_edit_read_cell(snap.interaction, at_cell, &cell) == LITRYN_OK &&
                  cell.kind == LITRYN_NATIVE_EDIT_HARDLINE && cell.bent);
            litryn_native_edit_bend bend, before;
            CHECK(litryn_native_edit_bend_get(snap.interaction, at_cell, &bend) == LITRYN_OK);
            /* The nearest bent cell before it, the last cluster of the text's line: the same
             * turn (one rigid map for the cell's block), whatever its anchor. */
            size_t prior = at_cell;
            bool bent = false;
            while (!bent && prior-- > 0)
            {
                CHECK(litryn_native_edit_read_cell(snap.interaction, prior, &cell) == LITRYN_OK);
                bent = cell.bent;
            }
            CHECK(bent &&
                  litryn_native_edit_bend_get(snap.interaction, prior, &before) == LITRYN_OK &&
                  !memcmp(bend.axes, before.axes, sizeof(bend.axes)));
            for (int k = 0; k < 2; ++k)
            {
                const litryn_i64 x = cell.left + k * (INT64_C(3) << 32), y = cell.top;
                litryn_i64 p[2], q[2];
                CHECK(litryn_turn_point(bend.axes, bend.place, bend.anchor, x, y, p) == LITRYN_OK &&
                      litryn_turn_point(before.axes, before.place, before.anchor, x, y, q) ==
                          LITRYN_OK &&
                      p[0] == q[0] && p[1] == q[1]);
            }
        }
        /* Backspace there removes the break (cell_empty_line_backspace); a key types there. */
        CHECK(settled_caret(session, &caret));
        key.sequence = 8;
        key.revision = litryn_editor_session_state(session).revision;
        key.target = caret;
        key.text = "S";
        CHECK(litryn_editor_session_execute(session, &key, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(strstr(bytes, "cd\\newline()S}"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Enter in cells turned a quarter, half over and three quarters writes \\newline() "
         "inside the text and at its end, where the empty turned line takes the caret and the next "
         "key, Backspace takes it back: as the session's default and as the worker runs it, equal "
         "to cold");
    return true;
}

/* Inline pictures in turned cells (LANGUAGE §8), as the session's default and as the worker
 * runs it: a key typed beside a picture in a quarter-turned cell, the picture removed by Backspace
 * after it, a half-turned cell's picture made taller and a quarter-turned one's wider in Source
 * (its line deeper across the cell and the cell's measure longer), each equal to cold and the
 * complete search. */
static bool turned_cell_pictures(void)
{
#define TP_PICTURE(width, height) "\\group(width:" width ",height:" height "){\\mark}"
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.2in)}\n"
        "\\paginate(s,width:4in,height:4in,margin:0.25in){\\table(column-widths:[1in,1fr]){"
        "\\row{a | \\cell(rotation:90deg){Lead " TP_PICTURE(
            "0.25in", "0.2in") " tail}}\n"
                               "\\row{b | \\cell(rotation:180deg){Up " TP_PICTURE(
                                   "0.25in", "0.2in") " side}}}\n\n"
                                                      "After.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1961, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        /* "a" 0-1, "Lead " 1-6, the picture 6-9 (one U+FFFC), " tail" 9-14: a key after "L". */
        CHECK(type_at(session, 2, 0, "X", 1));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        size_t length = 0;
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "{LXead \\group(width:0.25in"));
        CHECK(equals_cold(session, &report));
        /* Backspace after the picture, now 7-10: its whole command, both spaces kept. */
        CHECK(delete_adjacent(session, 10, true, false, 7, false, 2));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                     "rotation:90deg){LXead \\space()tail}"));
        CHECK(equals_cold(session, &report));
        CHECK(table_source_edit(session, "{LXead \\space()tail}",
                                "{LXead " TP_PICTURE("0.6in", "0.2in") " tail}", 3, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session, "{Up " TP_PICTURE("0.25in", "0.2in"),
                                "{Up " TP_PICTURE("0.25in", "0.5in"), 4, &report));
        CHECK(equals_reference(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef TP_PICTURE
    puts("PASS inline pictures in turned cells under typing beside them, one removed by Backspace, "
         "made wider and taller, each equal to cold and the complete search");
    return true;
}

/* Whether a deletion from `caret` (forward or backward) spans to a stop, as the page asks before
 * it sends a collapsed key. */
static bool deletion_spans(litryn_editor_session *session, litryn_live_edit_target caret,
                           bool forward)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    return litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
           litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
           litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, forward,
                                       &hit) == LITRYN_OK &&
           hit.outcome == LITRYN_NATIVE_EDIT_CARET;
}

/* Backspace at `caret` as the page sends it: over the cluster the stop before it ends
 * (litryn_native_edit_adjacent), or, where it finds none, as a collapsed deletion the planner
 * decides. */
static bool preview_backspace(litryn_editor_session *session, litryn_live_edit_target caret,
                              litryn_u64 sequence, litryn_editor_command *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, false,
                                      &hit) == LITRYN_OK);
    *out = (litryn_editor_command){.sequence = sequence,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        out->target.focus = hit.stop.id;
        out->action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
    }
    return true;
}

/* Backspace on the empty line a break at a cell's text end opens (LANGUAGE "Tables"): Enter there
 * writes `\\newline()` and leaves the caret on the new line; Backspace at it removes that break, as
 * Backspace at a line's start removes the break before it elsewhere, in a bare and a written
 * upright cell and in cells turned a quarter, half over and three quarters, as the session's
 * default and as the worker runs it, each equal to cold. The caret it leaves at the text's end
 * takes the next Backspace, deleting the last letter; Backspace at the cell's start still refuses.
 */
static bool cell_empty_line_backspace(void)
{
    static const char *const cells[5] = {"ab cd", "\\cell{ab cd}", "\\cell(rotation:90deg){ab cd}",
                                         "\\cell(rotation:180deg){ab cd}",
                                         "\\cell(rotation:270deg){ab cd}"};
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t run = 0; run < 10; ++run)
    {
        case_line = (int)run;
        char source[256], broken[256], shortened[256];
        snprintf(source, sizeof(source), "\\paginate(s){\\table{\\row{%s | x}}\n\nAfter.}\n",
                 cells[run % 5]);
        snprintf(broken, sizeof(broken), "%s", source);
        char *end = strstr(broken, "cd") + 2;
        memmove(end + 8, end, strlen(end) + 1);
        memcpy(end, "\\newline", 8);
        snprintf(shortened, sizeof(shortened), "%s", source);
        end = strstr(shortened, "cd") + 1;
        memmove(end, end + 1, strlen(end + 1) + 1);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (run >= 5)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2012, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* Enter after "cd", the cell text's last stop (logical 5). */
        litryn_live_edit_target at;
        CHECK(stop_target(session, 5, true, &at));
        litryn_editor_command enter = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, broken));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Backspace at the caret Enter left, on the empty line. Delete there finds no stop to
         * span to: the page sends it collapsed, and it refuses at the cell's end, bytes kept. */
        litryn_live_edit_target caret;
        CHECK(settled_caret(session, &caret));
        CHECK(!deletion_spans(session, caret, true));
        litryn_editor_command forward = {.sequence = 2,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = caret,
                                         .action = LITRYN_LIVE_EDIT_DELETE_FORWARD};
        CHECK(litryn_editor_session_execute(session, &forward, &receipt) == LITRYN_OK &&
              !receipt.update.committed && bytes_are(session, broken));
        litryn_editor_command back;
        CHECK(preview_backspace(session, caret, 3, &back));
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            fprintf(stderr, "empty cell line: run %zu status %u refusal %u target %zu anchor %zu\n",
                    run, (unsigned)receipt.status, receipt.edit_refusal, caret.target,
                    caret.anchor);
            CHECK(false);
        }
        CHECK(bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(table_packet_round_trip(session));
        /* The caret it leaves, at the text's end, takes the next Backspace. */
        CHECK(settled_caret(session, &caret));
        CHECK(preview_backspace(session, caret, 4, &back));
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, shortened));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* Backspace at the cell's start joins nothing. */
        CHECK(stop_target(session, 0, false, &at));
        CHECK(preview_backspace(session, at, 5, &back));
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
              !receipt.update.committed && bytes_are(session, shortened));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* An empty first line (a text starting with its break), in a cell and in a paragraph after
     * another: Backspace from its stop spans to nothing, so the page sends it collapsed as before
     * and the planner decides; Delete there spans over the break to the line after it; Backspace
     * at the line after it spans back over the break to that stop and removes the break, equal to
     * cold. */
    static const char *const leading[2] = {
        "\\paginate(s){\\table{\\row{\\cell{\\newline()ab} | x}}\n\nAfter.}\n",
        "\\paginate(s){Before.\n\n\\newline()ab}\n"};
    for (size_t k = 0; k < 2; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2013, &policy,
                                                      leading[k], strlen(leading[k]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        /* The empty line's hard-line stop, and the stop before the first cluster after it. */
        size_t empty = SIZE_MAX, first = SIZE_MAX, text = SIZE_MAX;
        for (size_t i = 0; i < geometry.count * 2 && first == SIZE_MAX; ++i)
        {
            litryn_native_edit_stop stop;
            litryn_native_edit_cell cell;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK ||
                litryn_native_edit_read_cell(snap.interaction, i / 2, &cell) != LITRYN_OK ||
                cell.kind != LITRYN_NATIVE_EDIT_HARDLINE)
            {
                continue;
            }
            for (size_t j = 0; j < geometry.count * 2 && first == SIZE_MAX; ++j)
            {
                litryn_native_edit_stop next;
                litryn_native_edit_cell after;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, j, &next) ==
                        LITRYN_OK &&
                    litryn_native_edit_read_cell(snap.interaction, j / 2, &after) == LITRYN_OK &&
                    after.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && next.target == stop.target &&
                    next.logical == stop.logical + 1 && !next.after)
                {
                    empty = i;
                    first = j;
                    text = stop.target;
                }
            }
        }
        CHECK(empty != SIZE_MAX && first != SIZE_MAX);
        litryn_live_edit_target at = {.epoch = snap.epoch,
                                      .generation = snap.generation,
                                      .revision = snap.revision,
                                      .attempt = snap.attempt,
                                      .publication = snap.publication,
                                      .evaluation = geometry.identity.evaluation,
                                      .resources = geometry.identity.resources,
                                      .target = text,
                                      .anchor = empty,
                                      .focus = empty};
        CHECK(!deletion_spans(session, at, false) && deletion_spans(session, at, true));
        litryn_native_edit_hit over;
        CHECK(litryn_native_edit_adjacent(snap.interaction, geometry.identity, empty, true,
                                          &over) == LITRYN_OK &&
              over.stop.id == first);
        at.anchor = at.focus = first;
        CHECK(deletion_spans(session, at, false));
        litryn_editor_command back;
        litryn_editor_receipt receipt;
        CHECK(preview_backspace(session, at, 1, &back) && back.target.focus == empty);
        CHECK(litryn_editor_session_execute(session, &back, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char joined[128];
        snprintf(joined, sizeof(joined), "%s", leading[k]);
        char *mark = strstr(joined, "\\newline()");
        memmove(mark, mark + 10, strlen(mark + 10) + 1);
        CHECK(bytes_are(session, joined));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Backspace on the empty line Enter opens at a cell's text end removes the break, in "
         "bare, written and turned cells, as the session's default and as the worker runs it, "
         "equal to cold");
    return true;
}

/* Links and row spans in turned cells (LANGUAGE §8), as the session's default and as the worker
 * runs it: a key typed into a link in a cell turned a quarter and one turned half over, into a
 * quarter-turned cell spanning two rows (which a longer line deepens past them) and beside it,
 * and the span removed: each equal to cold and to the complete search. Logical offsets before
 * the keys: "see " 0-4, "the site" 4-12, "go " 12-15, "there" 15-20, "Spanning" 20-28; each key
 * moves the later ones by one. */
static bool turned_links_and_spans(void)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(s){\\table(row-rule:black){\\row{\\cell(rotation:90deg){see "
        "\\link(\"https://example.org\"){the site}} | \\cell(rotation:180deg){go "
        "\\link(\"https://example.org/b\"){there}} | \\cell(rotation:90deg,row-span:2){Spanning}}\n"
        "\\row{a | b}}\n\nAfter.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2011, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        CHECK(table_packet_round_trip(session));

        static const struct
        {
            size_t at;
            const char *written;
        } keys[] = {{6, "{thXe site}"}, {18, "{thYere}"}, {25, "{SpaZnning}"}};

        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k)
        {
            CHECK(type_at(session, keys[k].at, 0, k == 0 ? "X" : k == 1 ? "Y" : "Z", 1 + k));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            size_t length = 0;
            CHECK(strstr((const char *)litryn_editor_session_bytes(session, &length),
                         keys[k].written));
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        CHECK(table_source_edit(session, "{SpaZnning}", "{Spanning down past both rows}", 4,
                                &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_source_edit(session,
                                ",row-span:2){Spanning down past both rows}}\n\\row{a | b}",
                                "){Spanning down past both rows}}\n\\row{a | b | c}", 5, &report));
        CHECK(equals_reference(session, &report));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A quarter-turned cell of two paragraphs is set at its widest line, over both: keys typed
     * into the shorter until it is the wider change the measure its untouched sibling is set at,
     * each equal to cold and to the complete search. "Short." 0-6, "Longer one." 6-17. */
    static const char two[] = "\\paginate(s){\\table{\\row{\\cell(rotation:90deg){Short.\n\n"
                              "Longer one.} | x}}\n\nAfter.}\n";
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
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2012, &policy,
                                                      two, sizeof(two) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        for (size_t k = 0; k < 8; ++k)
        {
            CHECK(type_at(session, 0, 0, "W", 1 + k));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            CHECK(equals_cold(session, &report) && equals_reference(session, &report));
        }
        size_t length = 0;
        CHECK(
            strstr((const char *)litryn_editor_session_bytes(session, &length), "{WWWWWWWWShort."));
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS links and row spans in turned cells under typing, a spanning cell deepened and its "
         "span removed, a two-paragraph cell's shorter paragraph made its widest, each equal to "
         "cold and the complete search");
    return true;
}

/* Deletion in turned cells (LANGUAGE §8), the Tables example's gauges table as written, first
 * in its text and on its own lines after a paragraph: a letter of a heading turned a quarter and
 * of one turned three quarters, of the cell turned half over and of an upright cell, each equal to
 * cold and alike in both shapes; a range with letters on both sides of a turned cell's edge clears
 * each cell's part (EDITING "Clearing cells"), and Backspace at its start does nothing. Logical
 * offsets are the table's own: "Watch" 0-5, "North pier" 5-15, "Outer wall" 15-25, "Inner basin"
 * 25-36, "First" 36-41, "2.1 m" 41-46,
 * ..., "off" 72-75. */
static bool turned_cell_deletion(void)
{
#define GAUGE_DECLARATIONS \
    "\\let(ink: (r: 32, g: 40, b: 52), hairline: (paint: ink, width: 0.5pt))\n" \
    "\\style(basic, font-family: \"Tinos\", font-size: 10pt, leading: 13pt, space-after: 5pt)\n" \
    "\\document(style: basic, size: a5, margin: 18mm)\n" \
    "\\style(table-head, font-weight: 700, stroke: (top: (paint: ink, width: 1pt), bottom: " \
    "hairline))\n"
#define GAUGES(watch, north, outer, inner, first, off) \
    "\\table(gauges, column-widths: [1fr, 14mm, 14mm, 14mm], header-rows: 1, header-style: " \
    "table-head,\n    row-rule: hairline, column-rule: hairline){\n" \
    "  \\row(min-height: 24mm){" watch " | \\cell(rotation: 90deg){" north "} | " \
    "\\cell(rotation: 90deg){" outer "} | \\cell(rotation: 270deg){" inner "}}\n" \
    "  \\row{First | " first " | 2.4 m | 1.8 m}\n" \
    "  \\row{Middle | 1.6 m | 1.9 m | \\cell(rotation: 180deg){" off "}}\n" \
    "  \\row{Morning | 0.9 m | 1.1 m | 0.7 m}\n" \
    "  \\caption{Gauges along the wall.}\n}"
#define WRITTEN GAUGES("Watch", "North pier", "Outer wall", "Inner basin", "2.1 m", "off")

    static const struct
    {
        size_t from, to;
        bool across;
        const char *expected;
    } rows[] = {
        {5, 6, false, GAUGES("Watch", "orth pier", "Outer wall", "Inner basin", "2.1 m", "off")},
        {30, 36, false, GAUGES("Watch", "North pier", "Outer wall", "Inner", "2.1 m", "off")},
        {72, 73, false, GAUGES("Watch", "North pier", "Outer wall", "Inner basin", "2.1 m", "ff")},
        {42, 43, false, GAUGES("Watch", "North pier", "Outer wall", "Inner basin", "21 m", "off")},
        {4, 6, false, GAUGES("Watc", "orth pier", "Outer wall", "Inner basin", "2.1 m", "off")},
        {24, 26, false, GAUGES("Watch", "North pier", "Outer wal", "nner basin", "2.1 m", "off")},
        {5, 5, true, NULL},
        {25, 25, true, NULL},
    };

    static const char *const shapes[2] = {"\\paginate(gauges){", "\\paginate(gauges){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[2048], expected[2048];
            snprintf(source, sizeof(source), GAUGE_DECLARATIONS "%s" WRITTEN "\n}\n",
                     shapes[shape]);
            snprintf(expected, sizeof(expected), GAUGE_DECLARATIONS "%s%s\n}\n", shapes[shape],
                     rows[row].expected ? rows[row].expected : WRITTEN);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1991,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            if (rows[row].across)
            {
                /* Backspace at a turned cell's start, as the editor sends it there. */
                litryn_live_edit_target caret;
                CHECK(stop_target(session, rows[row].from + shift[shape], false, &caret));
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = caret,
                                           .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed = receipt.status == LITRYN_OK && receipt.update.committed;
                CHECK(receipt.status == LITRYN_OK &&
                      receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_NONE);
            }
            else
            {
                CHECK(range_edit(session, rows[row].from + shift[shape], false,
                                 rows[row].to + shift[shape], true, "", false, 1, &committed));
            }
            if (committed != (rows[row].expected != NULL) || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "turned cell deletion: row %zu shape %zu %s: %.*s\n", row, shape,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }

    /* Format over turned text: Emphasis is written in a cell turned a quarter, and a strike in a
     * cell turned a quarter, three quarters or half over, drawn turned with its text, as in an
     * upright cell beside them; each equal to cold. */
    static const struct
    {
        structure_op op;
        size_t from, to;
        const char *expected;
    } formats[] = {
        {STRUCTURE_EMPHASIS, 5, 7,
         GAUGES("Watch", "\\emph{No}rth pier", "Outer wall", "Inner basin", "2.1 m", "off")},
        {STRUCTURE_STRIKE, 5, 7,
         GAUGES("Watch", "\\strike{No}rth pier", "Outer wall", "Inner basin", "2.1 m", "off")},
        {STRUCTURE_STRIKE, 25, 27,
         GAUGES("Watch", "North pier", "Outer wall", "\\strike{In}ner basin", "2.1 m", "off")},
        {STRUCTURE_STRIKE, 72, 74,
         GAUGES("Watch", "North pier", "Outer wall", "Inner basin", "2.1 m", "\\strike{of}f")},
        {STRUCTURE_STRIKE, 41, 44,
         GAUGES("Watch", "North pier", "Outer wall", "Inner basin", "\\strike{2.1} m", "off")},
    };

    for (size_t row = 0; row < sizeof(formats) / sizeof(*formats); ++row)
    {
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[2048], expected[2048];
            snprintf(source, sizeof(source), GAUGE_DECLARATIONS "%s" WRITTEN "\n}\n",
                     shapes[shape]);
            snprintf(expected, sizeof(expected), GAUGE_DECLARATIONS "%s%s\n}\n", shapes[shape],
                     formats[row].expected ? formats[row].expected : WRITTEN);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1997,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            bool committed;
            CHECK(structure_edit(session, formats[row].op, formats[row].from + shift[shape],
                                 formats[row].to + shift[shape], 1, &committed));
            CHECK(committed == (formats[row].expected != NULL) && bytes_are(session, expected));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef WRITTEN
#undef GAUGES
#undef GAUGE_DECLARATIONS
    puts("PASS letters delete in cells turned a quarter, three quarters and half over and in an "
         "upright cell beside them, alike in both shapes and each equal to cold; Backspace over a "
         "turned cell's edge refuses; Emphasis and a strike are written in turned text");
    return true;
}

/* A table written as the Tables example writes its tables, each row and its caption on their own
 * lines (standalone constructs in the table's body), first in its text and on its own lines after a
 * paragraph. Logical offsets are the table's own: "ab cd" 0-5, "ef" 5-7, "gh" 7-9, "ij" 9-11, then
 * the caption's read-only label, "Cap tion." 20-29. Letters delete in a bare and a written cell,
 * each equal to cold, alike in both shapes, and line breaks typed over a selection are written
 * `\\newline()` as in any cell, and a range from a row into the caption clears the cell's part and
 * the caption's; Enter over a selection, a range over a `|` with letters on both sides and the
 * collapsed Backspace and Delete the editor sends at a cell's edges are refused, the bytes kept. */
static bool table_row_lines_deletion(void)
{
#define ROWS(a, e, b) \
    "\\table{\n  \\row{" a " | " e "}\n  \\row{\\cell{" b "} | ij}\n  \\caption{Cap tion.}\n}"

    static const struct
    {
        size_t from, to;
        unsigned kind;        /* 0 range replaced by text, 1 Enter, 2 Backspace, 3 Delete. */
        const char *text;     /* The replacement. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {1, 2, 0, "", ROWS("a cd", "ef", "gh")},
        {7, 8, 0, "", ROWS("ab cd", "ef", "h")},
        {1, 3, 0, "X", ROWS("aXcd", "ef", "gh")},
        {1, 2, 1, "", ROWS("a\\newline\\space()cd", "ef", "gh")},
        {7, 8, 1, "", ROWS("ab cd", "ef", "\\newline()h")},
        {1, 2, 0, "x\n\ny", ROWS("ax\\newline\\newline()y cd", "ef", "gh")},
        {1, 2, 0, "x\ny", ROWS("ax\\newline()y cd", "ef", "gh")},
        {4, 6, 0, "", ROWS("ab c", "f", "gh")},
        {10, 21, 0, "",
         "\\table{\n  \\row{ab cd | ef}\n  \\row{\\cell{gh} | i}\n  \\caption{ap tion.}\n}"},
        {5, 5, 2, "", NULL},
        {7, 7, 2, "", NULL},
        {5, 5, 3, "", NULL},
        {11, 11, 3, "", NULL},
    };

    static const char *const shapes[2] = {"\\paginate(s){", "\\paginate(s){Before.\n\n"};
    static const size_t shift[2] = {0, 7};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (size_t shape = 0; shape < 2; ++shape)
        {
            char source[512], expected[512];
            snprintf(source, sizeof(source), "%s" ROWS("ab cd", "ef", "gh") "\n\nAfter.}\n",
                     shapes[shape]);
            snprintf(expected, sizeof(expected), "%s%s\n\nAfter.}\n", shapes[shape],
                     rows[row].expected ? rows[row].expected : ROWS("ab cd", "ef", "gh"));
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1995,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target a, b;
            const size_t from = rows[row].from + shift[shape], to = rows[row].to + shift[shape];
            const bool collapsed = rows[row].kind >= 2;
            CHECK(stop_target(session, from, collapsed && rows[row].kind == 3, &a));
            if (!collapsed)
            {
                CHECK(stop_target(session, to, true, &b));
                a.focus = b.anchor;
            }
            litryn_editor_command c = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = a,
                                       .action =
                                           rows[row].kind == 1   ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                           : rows[row].kind == 2 ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                           : rows[row].kind == 3 ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                                 : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = rows[row].kind ? NULL : rows[row].text,
                                       .length = rows[row].kind ? 0 : strlen(rows[row].text)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (committed != (rows[row].expected != NULL) || !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "row lines deletion: row %zu shape %zu %s: %.*s\n", row, shape,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                CHECK(false);
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef ROWS
    puts("PASS a table whose rows stand on their own lines: letters delete in its cells alike "
         "first in its text and after a paragraph, each equal to cold; Enter, ranges over a | or "
         "into the caption and Backspace and Delete at cells' edges refuse alike");
    return true;
}

/* A table command (EDITOR_APP "Tables from the page"), its text between marks
 * (test_marked_commands.h). */
typedef struct table_row
{
    litryn_table_operation operation;
    const char *before;
    const char *after;                /* NULL: refused, */
    litryn_live_edit_refusal refusal; /* for this, */
    unsigned problem;                 /* or for the problem it would be. */
    bool unshown;                     /* Given in Source alone: no page shows the table. */
    int turned[2]; /* The degrees the page's reading names before it and after it, 1 for none that
                    * all cells selected have. */
} table_row;

#define TABLE(rows) "Before.¶\\table{⏎" rows "⏎}¶After."
#define HEADED(rows) "Before.¶\\table(header-rows: 1){⏎" rows "⏎}¶After."
#define WIDE(widths, rows) "\\table(column-widths: [" widths "]){⏎" rows "⏎}"
static const table_row table_rows[] = {
    {.operation = LITRYN_TABLE_ROW_BELOW,
     .before = TABLE("  \\row{A‹›a | Bb}⏎  \\row{Cc | Dd}"),
     .after = TABLE("  \\row{Aa | Bb}⏎  \\row{\\cell{‹›} | \\cell{}}⏎  \\row{Cc | Dd}")},
    {.operation = LITRYN_TABLE_ROW_ABOVE,
     .before = TABLE("\\row{‹Aa | Bb}⏎\\row{Cc› | Dd}"),
     .after = TABLE("\\row{\\cell{‹›} | \\cell{}}⏎\\row{\\cell{} | \\cell{}}⏎\\row{Aa | Bb}⏎"
                    "\\row{Cc | Dd}")},
    {.operation = LITRYN_TABLE_COLUMN_BEFORE,
     .before = WIDE("1fr, 2fr", "\\row{Aa | B‹›b}⏎\\row{Cc | Dd}"),
     .after = WIDE("1fr, 2fr, 2fr", "\\row{Aa | \\cell{‹›} | Bb}⏎\\row{Cc | \\cell{} | Dd}")},
    {.operation = LITRYN_TABLE_COLUMN_AFTER,
     .before = WIDE("1fr, 2fr", "\\row{Aa | Bb}⏎\\row{Cc | Dd‹›}"),
     .after = WIDE("1fr, 2fr, 2fr", "\\row{Aa | Bb | \\cell{}}⏎\\row{Cc | Dd | \\cell{‹›}}")},
    {.operation = LITRYN_TABLE_ROWS_OUT,
     .before = TABLE("\\row{A‹›a | Bb}⏎-- of the second⏎\\row{Cc | \\strong{Dd}}"),
     .after = TABLE("-- of the second⏎\\row{‹›Cc | \\strong{Dd}}")},
    {.operation = LITRYN_TABLE_ROWS_OUT,
     .before = HEADED("\\row{‹Aa› | Bb}⏎\\row{Cc | Dd}"),
     .after = TABLE("\\row{‹›Cc | Dd}")},
    {.operation = LITRYN_TABLE_COLUMNS_OUT,
     .before = TABLE("\\row{⏎-- grouping⏎\\cell(span: 2){First two} | WO‹›RD}⏎\\row{A | B | C}"),
     .after = TABLE("\\row{⏎-- grouping⏎\\cell(span: 2){‹›First two}}⏎\\row{A | B}")},
    {.operation = LITRYN_TABLE_COLUMNS_OUT,
     .before = TABLE("\\row{\\strong{Aa} | ‹Bb | Cc›}⏎\\row{Dd | Ee | Ff}"),
     .after = TABLE("\\row{\\strong{‹›Aa}}⏎\\row{Dd}")},
    {.operation = LITRYN_TABLE_HEADER,
     .before = TABLE("\\row{Aa}⏎\\row{‹Bb›}"),
     .after = HEADED("\\row{Aa}⏎\\row{‹Bb›}")},
    {.operation = LITRYN_TABLE_HEADER,
     .before = HEADED("\\row{A‹›a}⏎\\row{Bb}"),
     .after = TABLE("\\row{A‹›a}⏎\\row{Bb}")},
    {.operation = LITRYN_TABLE_WHOLE,
     .before = TABLE("\\row{Aa}⏎\\row{‹Bb›}"),
     .after = "Before.¶\\table(keep-together: false){⏎\\row{Aa}⏎\\row{‹Bb›}⏎}¶After."},
    {.operation = LITRYN_TABLE_WHOLE,
     .before = "Before.¶\\table(keep-together: false){⏎\\row{Aa}⏎\\row{B‹›b}⏎}¶After.",
     .after = TABLE("\\row{Aa}⏎\\row{B‹›b}")},
    {.operation = LITRYN_TABLE_WHOLE,
     .before = "\\table(keep-together: false){\\caption{T‹›ides}\\row{Aa | Bb}}",
     .after = "\\table{\\caption{T‹›ides}\\row{Aa | Bb}}"},
    {.operation = LITRYN_TABLE_JOIN,
     .before = TABLE("\\row{‹Aa | \\cell[[B | b›]] | Cc}"),
     .after = TABLE("\\row{\\cell(span: 2){‹›Aa¶B | b} | Cc}")},
    /* The next cell's text and the one before it are selected, nothing written; a new row past the
     * last cell. */
    {.operation = LITRYN_TABLE_NEXT,
     .before = TABLE("\\row{A‹›a | \\cell(fill: red){\\strong{B b} c}}"),
     .after = TABLE("\\row{Aa | \\cell(fill: red){\\strong{‹B b} c›}}")},
    {.operation = LITRYN_TABLE_NEXT,
     .before = TABLE("\\row{A‹›a | \\cell{}}"),
     .after = TABLE("\\row{Aa | \\cell{‹›}}")},
    {.operation = LITRYN_TABLE_PREVIOUS,
     .before = TABLE("\\row{Aa | Bb}⏎\\row{‹Cc› | Dd}"),
     .after = TABLE("\\row{Aa | ‹Bb›}⏎\\row{Cc | Dd}")},
    {.operation = LITRYN_TABLE_PREVIOUS,
     .before = TABLE("\\row{A‹›a | Bb}"),
     .after = TABLE("\\row{A‹›a | Bb}")},
    {.operation = LITRYN_TABLE_NEXT,
     .before = "\\block(inset: 4pt){\\table{\\row{Aa | B‹›b}}}",
     .after = "\\block(inset: 4pt){\\table{\\row{Aa | Bb}\\row{\\cell{‹›} | \\cell{}}}}"},
    /* The table goes: the caret stands in the text after it, else in the text before it, else in
     * the text it was all of. */
    {.operation = LITRYN_TABLE_OUT,
     .before = "Before.¶\\table{⏎\\row{A‹›a | Bb}⏎}¶\\strong{After.}",
     .after = "Before.¶\\strong{‹›After.}"},
    {.operation = LITRYN_TABLE_OUT,
     .before = "Before.¶\\table{⏎\\row{Aa | ‹Bb›}⏎}",
     .after = "Before.‹›"},
    {.operation = LITRYN_TABLE_OUT,
     .before = "\\block(inset: 4pt){\\table{\\row{A‹›a}}}¶After.",
     .after = "\\block(inset: 4pt){‹›}¶After."},

    /* The cells turned, or set upright: what was selected stays so. */
    {.operation = LITRYN_TABLE_TURN_LEFT,
     .before = TABLE("\\row{A‹›a | Bb}⏎\\row{Cc | Dd}"),
     .after = TABLE("\\row{\\cell(rotation: 90deg){A‹›a} | Bb}⏎\\row{Cc | Dd}"),
     .turned = {0, 90}},
    {.operation = LITRYN_TABLE_TURN_RIGHT,
     .before = TABLE("\\row{Aa | ‹Bb | \\cell(fill: red){\\strong{Cc›}}}"),
     .after = TABLE("\\row{Aa | \\cell(rotation: 270deg){‹Bb} | \\cell(fill: red, rotation: "
                    "270deg){\\strong{Cc›}}}"),
     .turned = {0, 270}},
    {.operation = LITRYN_TABLE_TURN_OVER,
     .before = TABLE("\\row{\\cell(rotation: 90deg){‹Aa} | Bb›}"),
     .after = TABLE("\\row{\\cell(rotation: 180deg){‹Aa} | \\cell(rotation: 180deg){Bb›}}"),
     .turned = {1, 180}},
    {.operation = LITRYN_TABLE_UPRIGHT,
     .before = TABLE("\\row{Aa | \\cell(rotation: 90deg){B‹›b}}"),
     .after = TABLE("\\row{Aa | \\cell{B‹›b}}"),
     .turned = {90, 0}},
    {.operation = LITRYN_TABLE_TURN_LEFT,
     .before = TABLE("\\row{Aa | \\cell{‹›}}"),
     .after = TABLE("\\row{Aa | \\cell(rotation: 90deg){‹›}}"),
     .turned = {0, 90}},
    {.operation = LITRYN_TABLE_TURN_OVER,
     .before = TABLE("\\row{\\cell(rotation: 180deg){A‹›a} | Bb}"),
     .after = TABLE("\\row{\\cell(rotation: 180deg){A‹›a} | Bb}"),
     .turned = {180, 180}},
    {.operation = LITRYN_TABLE_TURN_OVER,
     .before = TABLE("\\row{\\cell{\\list{\\item{A‹›a}}} | Bb}"),
     .problem = 3155},
    {.operation = LITRYN_TABLE_TURN_RIGHT,
     .before = TABLE("\\row{A‹a\\footnote{Note.} | B›b}"),
     .problem = 3155},

    {.operation = LITRYN_TABLE_ROW_BELOW,
     .before = "No table ‹›here.",
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_NO_CELL},
    {.operation = LITRYN_TABLE_JOIN,
     .before = TABLE("\\row{‹Aa› | Bb}"),
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_ONE_CELL},
    {.operation = LITRYN_TABLE_JOIN,
     .before = HEADED("\\row{‹Aa | Bb}⏎\\row{Cc› | Dd}"),
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_ACROSS},
    {.operation = LITRYN_TABLE_JOIN,
     .before = TABLE("\\row{‹Aa | Bb›}⏎\\row{Cc}"),
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_PROBLEM,
     .unshown = true},
    {.operation = LITRYN_TABLE_ROW_ABOVE,
     .before = "\\table(header-rows: 2 - 1){\\row{A‹›a | Bb}⏎\\row{Cc | Dd}}",
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_NUMBER},
    {.operation = LITRYN_TABLE_COLUMNS_OUT,
     .before = "\\table(column-widths: widths){\\row{A‹›a | Bb}}",
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_COLUMNS,
     .unshown = true},
    {.operation = LITRYN_TABLE_ROWS_OUT,
     .before = TABLE("\\row[=[A‹›a | Bb]=]"),
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_LAST_ROW},
    {.operation = LITRYN_TABLE_COLUMNS_OUT,
     .before = TABLE("\\row[=[A | WO‹›RD | C]=]⏎\\row{D \\| E \\| F}"),
     .refusal = LITRYN_LIVE_EDIT_REFUSAL_TABLE_LAST_COLUMN},
};
#undef TABLE
#undef HEADED
#undef WIDE

/* What the page's reading of a place in `text` names its table: none, or whether it has header
 * rows, whether it stands whole (not where the last `keep-together` written is false) and by how
 * many degrees its cells selected are turned. */
static const char *table_read(const char *text, int turned, char out[80])
{
    static const char keeps[] = "keep-together: ";
    const char *kept = text ? strstr(text, keeps) : NULL;
    for (const char *next = kept; next; next = strstr(next + 1, keeps))
    {
        kept = next;
    }
    char turn[8] = "null";
    if (turned != 1)
    {
        (void)snprintf(turn, sizeof(turn), "%d", turned);
    }
    if (text && strstr(text, "\\table"))
    {
        (void)snprintf(out, 80, ",\"table\":{\"header\":%s,\"whole\":%s,\"turn\":%s},",
                       strstr(text, "header-rows") ? "true" : "false",
                       kept && kept[sizeof(keeps) - 1] == 'f' ? "false" : "true", turn);
        return out;
    }
    return text ? ",\"table\":null," : NULL;
}

static bool table_commands(void)
{
    size_t made = 0, refused = 0, failed = 0;
    for (size_t i = 0; i < 2 * COUNT(table_rows); ++i)
    {
        const table_row *const row = &table_rows[i / 2];
        const bool page = i % 2;
        char read[2][80];
        if (page && row->unshown)
        {
            continue;
        }
        const marked_command command = {.given = {.kind = LITRYN_EDITOR_TABLE_EDIT,
                                                  .format_visual = page,
                                                  .table_operation = row->operation},
                                        .head = "\\paginate(text){\n",
                                        .before = row->before,
                                        .after = row->after,
                                        .refusal = row->refusal,
                                        .problem = row->problem,
                                        .read = {table_read(row->before, row->turned[0], read[0]),
                                                 table_read(row->after, row->turned[1], read[1])}};
        if (!marked_command_holds(&command))
        {
            fprintf(stderr, "operation %d\n", (int)row->operation);
            ++failed;
        }
        *(row->after ? &made : &refused) += 1;
    }
    CHECK(!failed);
    /* Tab in text of no table is not a table's: nothing is refused, and nothing named. */
    static const char plain[] = "No table ‹›here.";
    for (int i = 0; i < 4; ++i)
    {
        marked_text text;
        document d;
        litryn_editor_receipt receipt;
        const litryn_editor_command tab = {.kind = LITRYN_EDITOR_TABLE_EDIT,
                                           .format_visual = i % 2,
                                           .table_operation =
                                               i / 2 ? LITRYN_TABLE_PREVIOUS : LITRYN_TABLE_NEXT};
        CHECK(marked_read(plain, sizeof(plain) - 1, &text) &&
              document_open_after(&d, "\\paginate(text){\n", &text));
        CHECK(command_given(&d, tab, &receipt));
        CHECK(receipt.status == LITRYN_OK && !receipt.update.committed && !receipt.has_selection &&
              holds_text(&d, &text, true) && document_close(&d));
    }
    printf("PASS %zu table commands on the page and in Source write their edits, select the cell "
           "they leave and go back in one Undo; %zu refused by name\n",
           made, refused);
    return true;
}

/* A table command in a text with a byte order mark, CRLF line endings, a character of two UTF-16
 * units before the table and a command no document has: it writes its own bytes alone. No memory
 * for a step of it leaves the document, its revision and its history as they were. */
static bool table_commands_whole_or_not(void)
{
    static const struct
    {
        litryn_table_operation operation;
        const char *from; /* The caret stands before this. */
        const char *after, *to;
    } rows[] = {

#define TEXT(rows) \
    "\357\273\277\\paginate(t){\r\n\\nosuch{\360\235\224\270}\r\n\r\n\\table{\r\n" rows \
    "\r\n}\r\n\r\nAfter it.\r\n}\r\n"
#define FIRST "  \\row{Aa | \316\262b} -- one"
        {LITRYN_TABLE_ROW_BELOW, "\316\262b",
         TEXT(FIRST "\r\n  \\row{\\cell{} | \\cell{}}\r\n  \\row{Cc | Dd}"), "} | \\cell{}}"},
        {LITRYN_TABLE_COLUMN_AFTER, "Aa",
         TEXT("  \\row{Aa | \\cell{} | \316\262b} -- one\r\n  \\row{Cc | \\cell{} | Dd}"),
         "} | \316\262b"},
        {LITRYN_TABLE_ROWS_OUT, "Aa", TEXT("  -- one\r\n  \\row{Cc | Dd}"), "Cc"},
        {LITRYN_TABLE_COLUMNS_OUT, "Dd", TEXT("  \\row{Aa} -- one\r\n  \\row{Cc}"), "Cc"},
        {LITRYN_TABLE_TURN_LEFT, "\316\262b",
         TEXT("  \\row{Aa | \\cell(rotation: 90deg){\316\262b}} -- one\r\n  \\row{Cc | Dd}"),
         "\316\262b"},
        {LITRYN_TABLE_OUT, "Cc",
         "\357\273\277\\paginate(t){\r\n\\nosuch{\360\235\224\270}\r\n\r\nAfter it.\r\n}\r\n",
         "After it."},
    };
    static const char source[] = TEXT(FIRST "\r\n  \\row{Cc | Dd}");
#undef TEXT
#undef FIRST
    size_t failures = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const litryn_editor_command c = {.kind = LITRYN_EDITOR_TABLE_EDIT,
                                         .table_operation = rows[i].operation};
        CHECK(marked_command_whole_or_not(source, c, rows[i].from, rows[i].after, rows[i].to,
                                          &failures));
    }
    printf("PASS %zu table commands write their own bytes alone, or with no memory for one of "
           "%zu steps nothing\n",
           COUNT(rows), failures);
    return true;
}

/* The publication session's cases (ctest's litryn.publication_session.<subject>.K), in order:
 * editing composed with the native publication stack, each against a cold open. */
static bool publication_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(table_editing());
    SESSION_CASE(wide_table_editing());
    SESSION_CASE(table_structure_editing());
    SESSION_CASE(table_break_editing());
    SESSION_CASE(tables_past_a_footnoted_column());
    SESSION_CASE(bands_leave_with_their_rows());
    SESSION_CASE(footnoted_tables_are_paragraphs());
    SESSION_CASE(table_row_span_editing());
    SESSION_CASE(table_rows_one_by_one());
    SESSION_CASE(table_span_editing());
    SESSION_CASE(table_turn_editing());
    SESSION_CASE(table_cell_deletion());
    SESSION_CASE(turned_cell_deletion());
    SESSION_CASE(table_row_lines_deletion());
    SESSION_CASE(quote_editing());
    SESSION_CASE(container_text_editing());
    SESSION_CASE(paragraph_edges_are_places());
    SESSION_CASE(word_moves_cross_paragraphs());
    SESSION_CASE(cell_enter_and_empty());
    SESSION_CASE(cell_interior_paragraphs());
    SESSION_CASE(turned_cell_breaks());
    SESSION_CASE(cell_empty_line_backspace());
    SESSION_CASE(turned_links_and_spans());
    SESSION_CASE(turned_cell_pictures());
    SESSION_CASE(table_commands());
    SESSION_CASE(table_commands_whole_or_not());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    return run_case_lists(argc, argv, NULL, publication_cases, &fonts);
}
