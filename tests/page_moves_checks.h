#ifndef LITRYN_PAGE_MOVES_CHECKS_H
#define LITRYN_PAGE_MOVES_CHECKS_H

/* The pages an edit's captures take from the last ones, moved (src/page_moves.h). Included by
 * test_publication_locality.c. */

/* Whether no line without a target or a component cuts the regions passed on from one chunk: two
 * neighbours of a page that hold regions one after another there, moved alike but in the numbers
 * one of them holds none of, are one segment. */
static bool regions_uncut(litryn_editor_session *s)
{
    litryn_live_snapshot snap;
    litryn_inspection_view v;
    litryn_inspection_work w;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.inspection &&
          litryn_native_inspection_get(snap.inspection, &v, &w) == LITRYN_OK && v.segment_count);
    litryn_inspection_segment a, b;
    CHECK(litryn_native_inspection_segment(snap.inspection, 0, &a) == LITRYN_OK);
    for (size_t k = 1; k < v.segment_count; ++k, a = b)
    {
        CHECK(litryn_native_inspection_segment(snap.inspection, k, &b) == LITRYN_OK);
        const bool follows = a.chunk == b.chunk && a.regions + a.region_count == b.regions &&
                             a.page == b.page && a.line == b.line && a.cluster == b.cluster &&
                             a.x == b.x && a.y == b.y;
        const bool target = a.extent.has_targets && b.extent.has_targets;
        const bool component = a.extent.has_components && b.extent.has_components;
        CHECK(!follows || (target && a.target != b.target) ||
              (component && a.component != b.component) ||
              (a.target == b.target && a.component == b.component));
    }
    return true;
}

/* Several edits before one publication, the same in three sessions (edits_all), and of the reusing
 * one's pages `built` (SIZE_MAX: any number) whose regions and cells are not the last
 * publication's: at most `lines` of their lines are built (SIZE_MAX: any number), the others proved
 * to stand there moved. */
static bool edits_move(session *t, const char *const *from, const char *const *to, size_t edits,
                       size_t built, size_t lines, const char *name)
{
    CHECK(edits_all(t, 3, from, to, edits, name) && regions_uncut(t[0].s));
    size_t pages[7] = {0};
    CHECK(reuse_tuple(t[0].s, "pageReuse", pages, 7) == 7);
    const litryn_stage_count moves = t[0].work.stage[LITRYN_STAGE_PAGE_MOVES];
    CHECK(pages[0] && moves.walked == pages[0] && !moves.copied);
    if (built == SIZE_MAX)
    {
        return true;
    }
    const size_t made = t[0].work.stage[LITRYN_STAGE_INSPECTION].made;
    if (pages[2] + built != pages[0] || made > lines)
    {
        fprintf(stderr,
                "%s: %zu of %zu pages taken, %zu matched, %zu lines moved beside them, %zu built\n",
                name, pages[2], pages[0], pages[1], pages[5], made);
    }
    CHECK(pages[0] > 4 && pages[2] + built == pages[0] && made <= lines &&
          !pages[5] == !(built && lines != SIZE_MAX));
    return true;
}

static bool edit_moves(session *t, const char *from, const char *to, size_t built, size_t lines,
                       const char *name)
{
    return edits_move(t, &from, &to, 1, built, lines, name);
}

/* Each page checked once, without a copy of the entries on it. */
static bool edit_checks_pages(session *t, const char *from, const char *to, const char *name)
{
    return edit_moves(t, from, to, SIZE_MAX, SIZE_MAX, name);
}

/* A comment between two paragraphs is in neither, and moves the source of what follows it alone:
 * the page it stands in, whose lines before it stand and whose lines after it move, is not taken
 * whole, and none of its lines is built, however many lines stand before the page. */
static bool comments_move_what_follows(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\paginate(a,width:4in,height:3in,margin:0.5in){A page of its "
                                "own.\n\n\\break(page)\n\n");
    for (size_t i = 0; i < 40; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the text, whose words fill a line and some more "
                              "of the next.\n\n%s",
                              i,
                              i % 9   ? ""
                              : i % 2 ? "-- Remark, odd.\n\n"
                                      : "-- Remark.\n\n");
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_moves(t, "Remark.", "A remark.", 1, 0, "a comment on the first page"));
    CHECK(edit_moves(t, "Paragraph 1 of", "Paragraph 1x of", 1, 2, "a letter after a comment"));
    static const char *const from[] = {"A remark.", "Remark, odd."};
    static const char *const to[] = {"Remark.", "A remark, odd."};
    CHECK(edits_move(t, from, to, 2, 2, 0, "two comments"));
    static const char *const lower[] = {"A page of its own.", "A remark, odd."};
    static const char *const higher[] = {"A page of its own.\n\nTwo lines.", "Remark, odd."};
    CHECK(edits_move(t, lower, higher, 2, 2, 1, "a line on a page before a comment"));
    /* The line at the break between the two paragraphs, which stands elsewhere, is. */
    CHECK(edit_moves(t, "-- Remark.\n\n", "", 1, 1, "a comment taken out"));
    CHECK(close_three(t));
    puts("PASS a comment between two paragraphs moves what follows it, and no line is built");
    return true;
}

/* A page that shows what the page of its number showed may hold other paragraphs of the same words,
 * which stood further on: it is the page those stood on. */
static bool pages_show_other_paragraphs(void)
{
#define SAME_PAGE "\n\n\n\\break(page)\n\nThe same words.\n\nAnd more."
    size_t n =
        (size_t)snprintf(source, CAP, "\\paginate(a,width:4in,height:3in,margin:0.5in){The start.");
    for (size_t i = 0; i < 12; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, SAME_PAGE);
    }
    n += (size_t)snprintf(source + n, CAP - n, "\n\n\n\\break(page)\n\nThe end.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_checks_pages(t, SAME_PAGE, SAME_PAGE SAME_PAGE, "the first of them twice"));
    CHECK(
        edit_checks_pages(t, "The start.\n\n\n\\break(page)\n\n", "", "the page before them gone"));
    CHECK(edit_checks_pages(t, NULL, NULL, "it again"));
    CHECK(edit_checks_pages(t, NULL, NULL, "the first of them once"));
    CHECK(close_three(t));
#undef SAME_PAGE
    puts("PASS a page that shows other paragraphs of the same words is the page they stood on");
    return true;
}

/* Only the page holding the split paragraph needs separate column boxes. */
static bool lanes_leave_other_pages(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(a,width:4in,height:3in,margin:0.5in){");
    for (size_t i = 0; i < 40; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the text, whose words fill a line and some more "
                              "of the next.\n\n",
                              i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "\\block(span: 1){The last words.}\n\nThe end.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_moves(t, "span: 1", "split: 2", 1, 2, "two lanes on the last page"));
    CHECK(edit_moves(t, NULL, NULL, 1, 2, "none again"));
    CHECK(close_three(t));
    puts("PASS lines set in lanes on one page leave the others taken");
    return true;
}

/* What pages passed on side by side moved is told of all of them together only where it is the same
 * and they stood side by side: not across a comment between two, nor where a blank page between
 * them is gone. */
static bool pages_move_apart(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(binding: left)\n"
                                "\\paginate(a,width:4in,height:3in,margin:0.5in){Page 0.");
    for (size_t i = 1; i < 12; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\n\n%s\\break(%s)\n\nPage %zu.",
                              i == 4 ? "-- Remark.\n\n" : "", i == 7 ? "right" : "page", i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_moves(t, "-- Remark.", "-- A remark.", 0, 0, "a comment between two pages"));
    /* Each printed page has one line and one inspection segment. Finding where the
     * next run begins at the comment and the blank page fits in a third visit per page. */
    CHECK(t[0].work.stage[LITRYN_STAGE_INSPECTION].walked <=
          3 * t[0].work.stage[LITRYN_STAGE_PAGE_MOVES].walked);
    CHECK(edit_checks_pages(t, "\\break(right)", "\\break( page)", "a blank page gone"));
    CHECK(edit_checks_pages(t, NULL, NULL, "the blank page again"));
    CHECK(close_three(t));
    puts("PASS pages that moved apart are told apart");
    return true;
}

/* An edit of a page that shows rows other pages show too: its page alone is painted again. */
static bool edit_paints_its_page(session *t, const char *from, const char *to, size_t lines,
                                 const char *name)
{
    litryn_serialization_profile sent = {0};
    t[0].native.serialization = &sent;
    CHECK(edit_moves(t, from, to, 1, lines, name));
    t[0].native.serialization = NULL;
    if (sent.painted_pages != 1)
    {
        fprintf(stderr, "%s: %zu of %zu pages painted\n", name, sent.painted_pages, sent.pages);
    }
    CHECK(sent.painted_pages == 1);
    return true;
}

/* The header and footer rows of a table repeated on every page (LANGUAGE §8) stand there without
 * being its lines: a page is taken with them where they stand as they did, and not where they are
 * higher. On the page that is not, the lines they are recorded with are built beside the edited
 * one. */
static bool repeated_rows_pass_with_their_pages(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\paginate(a,width:4in,height:3in,margin:0.5in){Before it.\n\n"
                                "\\table(header-rows:1,footer-rows:1){\\row{Head | Note}\n");
    for (size_t i = 0; i < 60; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\row{Row %zu | %zu}\n", i, i);
    }
    n += (size_t)snprintf(source + n, CAP - n, "\\row{Foot | End}}\n\nAfter it.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_paints_its_page(t, "Before it", "Before that", 2, "a letter before a table"));
    CHECK(edit_paints_its_page(t, "Row 2 |", "Row 2x |", 3, "a letter on the header's page"));
    CHECK(edit_paints_its_page(t, "Row 58 |", "Row 58x |", 3, "a letter on the footer's page"));
    CHECK(edit_paints_its_page(t, "Row 30 |", "Row 30x |", 3, "a letter in a row"));
    CHECK(edit_checks_pages(t, "Head |", "Head\\newline()Two |", "a higher header row"));
    CHECK(edit_moves(t, "Before that", "Before it", 1, 2, "a letter before a higher header row"));
    CHECK(edit_checks_pages(t, "Foot |", "Foot\\newline()Two |", "a higher footer row"));
    CHECK(edit_checks_pages(t, NULL, NULL, "the footer row as it was"));
    CHECK(edit_checks_pages(t, "header-rows:1", "header-rows:0", "no row repeated above"));
    CHECK(edit_checks_pages(t, NULL, NULL, "the header row again"));
    CHECK(close_three(t));
    puts("PASS a page is taken with the rows repeated on it");
    return true;
}

/* The window and the edit are far apart. Neither needs the paint of the tables between.
 * Changing one of the late rows still agrees with the complete publication, on a sparse
 * display and after completing it. */
static bool edit_last_table(size_t count, litryn_stage_count *measured)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(a,width:4in,height:3in,margin:0.5in){");
    for (size_t i = 0; i < count; ++i)
    {
        n += (size_t)snprintf(
            source + n, CAP - n,
            "%sTitle.\n\n\\table(stroke:red){\\row{Body %s | Value}\\row{Left | Right}}\n\n",
            i ? "\\break(page)\n\n" : "", i + 1 == count ? "15" : "10");
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    litryn_vector last = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &last));
    t[1].native.work = &t[1].work;
    litryn_vector whole[2] = {0};
    CHECK(stopping_edit(t, 1, "Body 15", "Body 16", whole));
    stopped_pages pages = {0};
    CHECK(stopped_pages_of(whole, &last, &pages));
    const litryn_stage_count work = t[1].work.stage[LITRYN_STAGE_TABLES];
    CHECK(pages.count == count && pages.exact[0] && pages.exact[count - 1]);
    for (size_t i = 1; i + 1 < count; ++i)
    {
        CHECK(!pages.exact[i]);
    }
    /* Reveal four tables. Next reveal one more before those four while
     * the last one grows. Their columns stay on their pages but move one
     * place in the sequence. Each exact page must still paint alike. */
    for (size_t j = 0; j < 2; ++j)
    {
        litryn_vector_destroy(&last);
        last = whole[0];
        whole[0] = (litryn_vector){0};
        litryn_vector_destroy(&whole[1]);
        t[1].work = (litryn_stage_work){0};
        t[1].native.demand.built[0].first = 2 - j;
        CHECK(stopping_edit(t, 6, j ? "Body 17" : "Body 16",
                            j ? "Body 18\\newline()Line" : "Body 17", whole));
        t[1].native.demand.built[0].first = 0;
        CHECK(stopped_pages_of(whole, &last, &pages) && pages.count == count);
        for (size_t p = 0; p < count; ++p)
        {
            CHECK(pages.exact[p] == (!p || p + 1 == count || (p >= 2 - j && p < 6)));
        }
        const litryn_stage_count kept = t[1].work.stage[LITRYN_STAGE_TABLES];
        CHECK(kept.made == (j ? 2u : 4u) && kept.compared == 6 && kept.walked <= (j ? 88u : 116u));
    }
    litryn_vector_destroy(&last);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(completed_alike(t, whole));
    /* One column on each exact page. Count the directory too. */
    *measured = work;
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(close_sessions(t, 2));
    return true;
}

static bool sparse_table_paint(void)
{
    litryn_stage_count near, far;
    CHECK(edit_last_table(16, &near) && edit_last_table(128, &far));
    printf("sparse tables: 16 pages %zu made %zu compared %zu walked, "
           "128 pages %zu made %zu compared %zu walked\n",
           near.made, near.compared, near.walked, far.made, far.compared, far.walked);
    CHECK(near.made + near.compared <= 2 && near.walked <= 44);
    CHECK(far.made == near.made && far.compared == near.compared && far.walked == near.walked);
    puts("PASS table paint stays on the pages placed");
    return true;
}

/* A column's row holds the paint of the parts of tables in it, a repeated header and footer
 * included. A column that moves with its page takes it from the previous capture. An edit makes
 * again the columns that read a paragraph of it, and one that changes what a table is painted
 * with those of all its parts, even where all lines stay where they were. Every edit compares all
 * three publications with cold. The tables follow one another, or start a page each (`apart`). */
static bool tables_keep_their_paint_in(bool apart)
{
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\paginate(a,width:4in,height:3in,margin:0.5in){Before.\n\n\\break(page)\n\nSame.\n\n");
    for (size_t t = 0; t < 3; ++t)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "%s"
                              "\\table(header-rows:1,footer-rows:1,stroke:%s){\\row{Head | Note}\n",
                              apart ? "\\break(page)\n\n" : "", t == 1 ? "red" : "black");
        for (size_t i = 0; i < (t == 1 ? 18u : 2u); ++i)
        {
            n += (size_t)snprintf(source + n, CAP - n, "\\row{Body %zu | Cell %zu}\n", t, i);
        }
        n += (size_t)snprintf(source + n, CAP - n, "\\row{Foot | End}}\n\n");
    }
    n += (size_t)snprintf(source + n, CAP - n, "\\break(page)\n\nAfter.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(t[0].work.stage[LITRYN_STAGE_TABLES].made == (apart ? 9 : 8));

    static const struct
    {
        const char *from, *to, *name;
        size_t made, compared[2], walked;
    } changes[] = {
        {"After.", "Later.", "a letter on a page after the tables", 0, {2, 2}, 73},
        {"Before.", "Before.\\newline()Again.", "a line on a page before them", 1, {2, 4}, 71},
        {"Cell 6", "Cell 7", "a cell of the same size", 0, {2, 2}, 168},
        {"Cell 7", "Cell 7\\newline()Line", "a taller cell", 1, {2, 2}, 168},
        {"stroke:red", "stroke:black", "paint only", 4, {10, 10}, 363},
        {NULL, NULL, "the previous paint", 4, {10, 10}, 363},
        {"Later.", "After.", "a letter beyond the restored paint", 0, {2, 2}, 73}};

    for (size_t k = 0; k < sizeof(changes) / sizeof(*changes); ++k)
    {
        CHECK(edit_checks_pages(t, changes[k].from, changes[k].to, changes[k].name));
        const litryn_stage_count work = t[0].work.stage[LITRYN_STAGE_TABLES];
        CHECK(work.made == changes[k].made && work.compared == changes[k].compared[apart] &&
              work.walked <= changes[k].walked);
    }
    /* Replacing prose by a new table in the source changes the declaration
     * order. A table on a page that stands is taken all the same. */
    const char *from[] = {"Same.", "Body 2 | Cell 1"};
    const char *to[] = {"\\table(stroke:blue){\\row{New | Box}}", "Body 2 | Cell 1\\newline()Line"};
    CHECK(edits_move(t, from, to, 2, SIZE_MAX, SIZE_MAX, "a table inserted before other tables"));
    size_t pages[7];
    CHECK(reuse_tuple(t[0].s, "pageReuse", pages, 7) == 7);
    const litryn_stage_count all = t[0].work.stage[LITRYN_STAGE_TABLES];
    if (pages[2] != (apart ? 7 : 6) || all.made != 2 || all.compared != (apart ? 3 : 2))
    {
        fprintf(stderr, "%s: %zu of %zu pages taken, %zu columns made, %zu compared\n",
                apart ? "a page each" : "one after another", pages[2], pages[0], all.made,
                all.compared);
        return false;
    }
    return close_three(t);
}

static bool tables_keep_their_paint(void)
{
    CHECK(tables_keep_their_paint_in(false) && tables_keep_their_paint_in(true));
    puts("PASS a table's paint moves with the columns of its parts");
    return true;
}

/* A command's empty input has a caret's place on the line it stands in, which is taken with its
 * page, and with its line where the page is not. Its target is numbered where it stands among the
 * paragraph's own, and its group before that of the text's own words: a target or an input more
 * after its page moves the one and not the other. A page or a line that shows the same words
 * without the place is another. */
static bool empty_inputs_pass_with_their_pages(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\command(said, inputs: (shown: 1), subject: shown, takes: inline)"
                                "{if shown == 0 then return doc.content{'[', ']'} end "
                                "return doc.content{'[', doc.forward(body), ']'}}\n"
                                "\\paginate(a,width:4in,height:3in,margin:0.5in){");
    for (size_t i = 0; i < 40; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the text%s, whose words fill a line and some more "
                              "of the next.\n\n",
                              i, i % 6 == 1 ? " \\said(1){}" : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "At a line's end \\said(1){}\n\nThe end.}\n");
    CHECK(n < CAP);
    trust_sessions = true;
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_moves(t, "Paragraph 0 of", "Paragraph 0x of", 1, 2, "a letter before empty inputs"));
    CHECK(edit_moves(t, "Paragraph 0x of", "Paragraph\n\n0x of", 11, 3, "an Enter before them"));
    CHECK(edit_moves(t, NULL, NULL, 11, 2, "the Backspace after it"));
    CHECK(edit_checks_pages(t, "\\said(1){}", "\\said(1){ }", "a space in an empty input"));
    CHECK(edit_moves(t, "Paragraph 0x of", "Paragraph 0 of", 1, 2, "a letter before it"));
    CHECK(edit_checks_pages(t, "\\said(1){ }", "\\said(1){Word}", "words in an input"));
    CHECK(edit_checks_pages(t, NULL, NULL, "an input empty again"));
    CHECK(edit_checks_pages(t, "\\said(1){}", "\\said(0){}", "an input nothing is made of"));
    CHECK(edit_checks_pages(t, NULL, NULL, "its place again"));
    CHECK(edit_checks_pages(t, "end \\said(1){}", "end \\said(0){}", "none at a line's end"));
    CHECK(edit_checks_pages(t, NULL, NULL, "that one's place again"));
    CHECK(edit_checks_pages(t, "The end", "The \\emph{end}", "targets after them"));
    CHECK(edit_checks_pages(t, "\\emph{end}", "\\said{end}", "an input in the place of one"));
    CHECK(close_three(t));
    trust_sessions = false;
    puts("PASS a page is taken with the places of the empty inputs on it");
    return true;
}

/* The line of a note's number holds no target, and of a note whose paragraph was made again it
 * alone tells how it moved: it stays in one piece with the lines about it, edit after edit. */
static bool numbers_of_notes_move_with_their_lines(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(a,width:4in,height:3in,margin:0.5in){");
    for (size_t i = 0; i < 40; ++i)
    {
        char note[64] = {0};
        if (i % 2)
        {
            (void)snprintf(note, sizeof(note), "\\footnote{A note on %zu.}", i);
        }
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the text%s, whose words fill a line and some more "
                              "of the next.\n\n",
                              i, note);
    }
    n += (size_t)snprintf(source + n, CAP - n, "The end.}\n");
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_checks_pages(t, "Paragraph 1 of", "Paragraph\n\n1 of", "a noted paragraph split"));
    CHECK(edit_checks_pages(t, "Paragraph 3 of", "Paragraph\n\n3 of", "the next one split"));
    CHECK(edit_checks_pages(t, "Paragraph\n\n1 of", "Paragraph 1 of", "the first joined"));
    CHECK(edit_checks_pages(t, "Paragraph\n\n3 of", "Paragraph 3 of", "the next one joined"));
    /* Two changes before the same publication, one in each flow with
     * unchanged pages between them: the pages of the two are built. The
     * next publication undoes both. */
    static const char *const from[] = {"Paragraph 5 of", "A note on 25."};
    static const char *const to[] = {"Paragraph 5a of", "A note about 25."};
    static const char *const undo[] = {NULL, NULL};
    CHECK(edits_move(t, from, to, 2, 2, 3, "an earlier paragraph and a later note"));
    CHECK(edits_move(t, undo, undo, 2, 2, 3, "both edits undone"));
    CHECK(close_three(t));
    puts("PASS the numbers of notes stay in one piece with the lines about them");
    return true;
}

/* A line holding nothing has the caret its paragraph is itself, and no words to tell how far that
 * one's number moved. Its page, which shows what it did, is not taken where the paragraph was made
 * again. */
static bool empty_lines_move_with_their_paragraphs(void)
{
    static const char text[] =
        "\\paginate(a,width:4in,height:3in,margin:0.5in){One.\n\n\\break(page)"
        "\n\n\\quote{}\n\n\\break(page)\n\n\\heading(numbering: \"Part {n}\"){}\n\n"
        "\\break(page)\n\nFour.}\n";
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, false));
    static const char *const from[] = {"One.", "\\quote{}", "{n}\"){}"};
    static const char *const to[] = {"One \\emph{more}.", "\\quote{ }", "{n}\"){ }"};
    CHECK(edits_move(t, from, to, 3, SIZE_MAX, SIZE_MAX, "targets before them"));
    CHECK(edit_checks_pages(t, NULL, NULL, "the targets gone"));
    CHECK(edit_checks_pages(
        t, "(numbering:", "( numbering:", "the empty body moved in its construct"));
    CHECK(close_three(t));
    puts("PASS a page showing a body with nothing in it is made again with that body");
    return true;
}

/* A line of a paragraph made again is taken where calls give its words as before and their numbers
 * moved alike, not where a call that shows nothing came before one of them; and words given to a
 * call have their caret's place only where it shows them once. */
static bool lines_tell_who_gives_their_words(void)
{
    static const char text[] =
        "\\command(mark){return doc.content{'Word'}}\n"
        "\\command(sign){return doc.content{'Word'}}\n"
        "\\command(silent){return doc.content{}}\n"
        "\\command(said, inputs: (times: 1), subject: times, takes: inline){return doc.content{"
        "doc.forward(body), doc.newline(), times == 2 and doc.forward(body) or 'Word'}}\n"
        "\\paginate(a,width:4in,height:4in,margin:1in){One.\n\n\\break(page)\n\n"
        "Two \\said(1){Word}.\n\n\\break(page)\n\n"
        "Three \\mark()\\silent()\nand \\mark() there.\n\n"
        "\\break(page)\n\nFour.\n\n\\break(page)\n\nFive.}\n";
    trust_sessions = true;
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, false));
    CHECK(
        edit_moves(t, "Three \\mark()", "Three \\sign()", 0, 0, "another call") &&
        edit_checks_pages(t, "\\sign()\\silent()", "\\silent()\\sign()", "a call before another") &&
        edit_checks_pages(t, NULL, NULL, "the call behind it") &&
        edit_checks_pages(t, "Two \\said(1)", "Two \\said(2)", "words shown twice") &&
        edit_checks_pages(t, NULL, NULL, "words shown once"));
    CHECK(close_three(t));
    trust_sessions = false;
    puts("PASS a line made again is taken where the same calls give its words");
    return true;
}

/* A line of a paragraph made again is taken with its carets' places only where its words are
 * written as they were: a heading's title that a reference shows is written where the reference
 * is, words as many bytes long where they stand; the reference ends elsewhere once a comment is
 * longer before it or it is written shorter; and one space shown for two at a line's end has both
 * their bytes. */
static bool lines_tell_how_their_words_are_written(void)
{
#define TITLE "Uncharacteristically"
    static const char *const words[] = {"One",     "two",       "three",    "four",     "five",
                                        "six",     "seven",     "eight",    "nine",     "ten",
                                        "eleven",  "twelve",    "thirteen", "fourteen", "fifteen",
                                        "sixteen", "seventeen", "eighteen"};

    enum
    {
        WORDS = sizeof(words) / sizeof(*words)
    };

    size_t n = (size_t)snprintf(
        source, CAP,
        "\\paginate(a,width:4in,height:6in,margin:0.5in){\\heading(h){" TITLE "}\n\n"
        "Its \\emph{" TITLE "} name.\n\n"
        "Called\\newline()\n-- Remark.\n\\ref(h, show: title)\n\n");
    for (size_t i = 0; i < WORDS; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%s%s", words[i], i + 1 < WORDS ? " " : ".}\n");
    }
    CHECK(n < CAP);
    session t[3];
    CHECK(open_three(t, source, n, false));
    CHECK(edit_checks_pages(t, "Its \\emph{" TITLE "}", "Its \\emph{\\ref(h, show: title)}",
                            "a title shown") &&
          edit_checks_pages(t, NULL, NULL, "the same words") &&
          edit_checks_pages(t, "-- Remark.", "-- A remark.", "a comment before a reference") &&
          edit_checks_pages(t, "\\ref(h, show: title)", "\\ref(h,show:title)",
                            "a reference shorter"));
    for (size_t i = 0; i + 1 < WORDS; ++i)
    {
        char one[32];
        char two[32];
        snprintf(one, sizeof(one), "%s %s", words[i], words[i + 1]);
        snprintf(two, sizeof(two), "%s  %s", words[i], words[i + 1]);
        CHECK(edit_checks_pages(t, one, two, "a second space"));
    }
    CHECK(close_three(t));
#undef TITLE
    puts("PASS a line made again is taken where its words are written as they were");
    return true;
}

#define LONG "Counterrevolutionary"
#define OTHER "internationalizations"

/* Two lines of one look are matched whatever texts they stand in, so a line of a paragraph made
 * again is taken only where its records say the same: not where the break before it is another, or
 * it lies elsewhere in its word, holds other characters of the same look or belongs to a formula
 * that goes on otherwise. */
static bool lines_of_one_look_are_told_apart(void)
{
    static const char text[] =
        "\\document(math-font: \"STIX Two Math\", hyphenate: false)\n"
        "\\paginate(a,width:2.5in,height:4in,margin:0.25in){" LONG " " OTHER
        ".\n\n\\break(page)\n\nThe \\(aaaaaaaaaaaaaaaaaaaa+bbbbbbbbbbbbbbbbbbbb+cccc\\) sum.\n\n"
        "\\break(page)\n\nIncomprehensibilities " LONG "-" OTHER "-" LONG ".\n\nLast.\n\n"
        "\\break(page)\n\n\\format(font-family: \"Source Serif 4\"){An office there.}}\n";
    litryn_live_native_policy saved;
    CHECK(give_maths_face(&saved));
    static const char *const family[] = {"Source Serif 4"};
    litryn_font_resource *const faces = session_families_open(family, 1);
    CHECK(faces);
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, false));
    CHECK(edit_checks_pages(t, LONG " " OTHER, LONG " \\emph{" OTHER "}", "style after a wrap") &&
          edit_checks_pages(t, LONG " \\emph{", LONG " \\strong{ }\\emph{",
                            "two sources for a space before a wrap") &&
          edit_checks_pages(t, NULL, NULL, "one source for the space again") &&
          edit_checks_pages(t, NULL, NULL, "one target again"));
    CHECK(edit_checks_pages(t, LONG " " OTHER, LONG "\\newline()" OTHER, "a break for a space") &&
          edit_checks_pages(t, NULL, NULL, "a space again"));
    CHECK(edit_checks_pages(t, "+cccc\\)", "ccccc\\)", "a formula of fewer pieces"));
    CHECK(edit_checks_pages(t, "office", "o\ufb03ce", "one character with the look of three"));
    static const char *const from[] = {LONG "-" OTHER "-", "Last."};
    static const char *const to[] = {OTHER "-" LONG "-", "Last.\n\nNow."};
    CHECK(edits_move(t, from, to, 2, SIZE_MAX, SIZE_MAX,
                     "a word's parts in another order, a line more after it"));
    CHECK(close_three(t));
    session_families_close(faces);
    session_native = saved;
    puts("PASS a line made again is told from another of the same look");
    return true;
}

/* Where a sentence ends at a line's end is told by the text after it: the lines that pass on though
 * one between them is gone have their ends read again, and none is built. */
static bool lines_read_their_ends_anew(void)
{
    static const char text[] =
        "\\document(hyphenate: false)\n"
        "\\paginate(a,width:2.5in,height:4in,margin:0.25in){" LONG ". Incomprehensibilities " OTHER
        ".\n\n\\break(page)\n\nTwo.\n\n\\break(page)\n\nThree.\n\n\\break(page)\n\nFour.\n\n"
        "\\break(page)\n\nFive.}\n";
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, false));
    CHECK(edit_moves(t, "Incomprehensibilities ", "", 1, 0, "a line before a small letter gone") &&
          edit_moves(t, NULL, NULL, 1, 1, "it again"));
    CHECK(close_three(t));
    puts("PASS a line taken ends its sentence as the text after it now tells");
    return true;
}

/* A page in view shows lines of a paragraph that also stands on pending pages: they are taken, and
 * what they say of the text around them is read again. Where the paragraph's own text begins (a
 * call that gives its own words shows no typed ones), whether a sentence ends before them, whether
 * a word goes on after them (it does after a hyphenation point, before a letter), past a forced
 * break too, and where a sentence ends in a line taken from another place in its paragraph. */
static bool lines_read_the_text_of_pending_pages(void)
{
#define STYLE \
    "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n" \
    "\\document(style:basic,hyphenate:false)\n"
#define PAGES "\\paginate(a,width:2.5in,height:2in,margin:0.25in){" /* Of six lines. */
#define TITLE LONG " Incomprehensibilities " OTHER
#define LAST "contemporaneousnesses internationalized institutionalization.\n\n"
#define FIVE LONG ". " LONG ". " LONG ". " LONG ". " LONG ". "
#define SIX FIVE LONG ". "

    static const struct
    {
        const char *text;
        size_t opened;    /* Pages of the text opened that are exact, zero for every one. */
        size_t from, end; /* The pages in view of the edit. */
        const char *was, *is;
    } edits[] = {
        {STYLE "\\command(said, inputs: (typed: 1), subject: typed, takes: inline){if typed == 0 "
               "then return doc.content{'" TITLE "'} end return doc.content{doc.forward(body)}}\n"
               "\\let(known: 1)\n" PAGES "One, \\known().\n\nTwo.\n\nThree.\n\n\\said(known){" TITLE
               "} " LAST "The end, \\known().}\n",
         0, 1, 2, "\\let(known: 1)", "\\let(known: 0)"},
        {STYLE PAGES "One.\n\nTwo.\n\nThree.\n\n" TITLE ". C" LAST "The end.}\n", 0, 1, 2,
         OTHER ". C", OTHER ", C"},
        {STYLE PAGES "One.\n\nTwo.\n\nThree.\n\nFour.\n\n" LONG "\\newline()" LONG "\u2027" OTHER
                     "\\newline()" SIX LONG ". The end.}\n",
         0, 0, 1, OTHER "\\newline()" SIX, "(nternationalizations\\newline()" FIVE LONG ", "},
        {STYLE PAGES SIX SIX SIX OTHER ". " SIX "The end.\n\nLast.}\n", 2, 2, 3, "Last.",
         "One.\n\nTwo.\n\nThree.\n\nFour.\n\nFive.\n\nSix.\n\nLast."},
    };

    trust_sessions = true;
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        session t[2];
        litryn_vector whole[2] = {0};
        CHECK(open_stopping(t, edits[k].text, strlen(edits[k].text), edits[k].opened));
        some_pages(&t[1].native.demand, edits[k].opened);
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(session_trust_now(t[i].s, ++t[i].sequence) &&
                  litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
                  t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        }
        t[1].native.demand.built[0].first = edits[k].from;
        CHECK(stopping_edit(t, edits[k].end, edits[k].was, edits[k].is, whole));
        t[1].native.demand.built[0].first = 0;
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        session_close(&t[0]);
        session_close(&t[1]);
    }
    trust_sessions = false;
#undef SIX
#undef FIVE
#undef LAST
#undef TITLE
#undef PAGES
#undef STYLE
    puts("PASS a line taken in view reads the text of the pending pages around it");
    return true;
}

#undef OTHER
#undef LONG
#endif
