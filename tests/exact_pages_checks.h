#ifndef LITRYN_EXACT_PAGES_CHECKS_H
#define LITRYN_EXACT_PAGES_CHECKS_H
/* Included by test_publication_locality.c after its session fixtures, which it reads: the pages a
 * publication makes exact, a selection's ends, the pages a source position or a reveal reaches, and
 * the pages an edit leaves pending. */
#include "native_edit_sources.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

/* Exact pages as a set (PUBLISHING "Pending pages"): an edit far from the window makes exact the
 * window, the edit's page, and the pages taken whole from the last
 * publication's exact ones, and no other page; the pages between stay pending, those never painted
 * blank. The exact pages paint as the whole session's, the numbers of their rules, paragraph
 * boxes and objects in text too; a second key there makes no more pages exact; a window moved
 * further on makes its own pages exact besides, a completion's batch its first pages, and an asked
 * page its own; the completion equals the whole session's, and a cold build. `before` stands before
 * the text: with a header in it, each page holds two texts. */
static bool exact_pages_are_a_set(const char *before)
{
    size_t n = (size_t)snprintf(source, CAP, "%s\\paginate(body){", before);
    for (size_t p = 0; p < 420; ++p)
    {
        const bool boxed = p % 5 == 1;
        n += (size_t)snprintf(source + n, CAP - n,
                              "%sParagraph %zu of the body has \\underline{enough} words to wrap "
                              "across several lines of its generated page, a "
                              "\\rectangle(width:4pt,height:4pt,fill:black) and a few more "
                              "words.%s\n\n",
                              boxed ? "\\block(fill:(r:230,g:230,b:230)){" : "", p,
                              boxed ? "}" : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 2));
    const char *edits[2][2] = {{"Paragraph 300 of", "Paragraph 300 Z of"},
                               {"Paragraph 300 Z of", "Paragraph 300 ZZ of"}};
    size_t edited = SIZE_MAX;
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 2, edits[k][0], edits[k][1], whole));
        const size_t pages = sections_pages(&whole[0]);
        unsigned char states[512];
        CHECK(pages > 12 && pages <= sizeof(states) && sections_pages(&whole[1]) == pages &&
              page_states(&whole[1], pages, states));
        size_t exact = 0;
        edited = SIZE_MAX;
        const char *from[2] = {0};
        for (size_t p = 0; p < pages; ++p)
        {
            const unsigned char *a, *b;
            size_t an, bn;
            CHECK(page_paint_from(&whole[0], &from[0], p, &a, &an) &&
                  page_paint_from(&whole[1], &from[1], p, &b, &bn));
            if (states[p] & 1)
            {
                CHECK(an == bn && !memcmp(a, b, an));
                ++exact;
                edited = p >= 2 && edited == SIZE_MAX ? p : edited;
                continue;
            }
            /* Pending: never painted before the window's, so blank. */
            CHECK(states[p] == 4);
        }
        /* The window, then the edit's page, and nothing else. */
        CHECK(states[0] == 1 && states[1] == 1 && edited != SIZE_MAX && edited > 3 &&
              edited + 1 < pages && exact == 3);
        CHECK(stops_found_by_place((session[2]){t[1], t[0]}, states));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
    }
    CHECK(edited > 10);
    const size_t moved[] = {0, 1, 8, 9, edited, SIZE_MAX};
    CHECK(set_states(t, 8, 10, 0, moved));
    const size_t batch[] = {0, 1, 2, 3, 4, 5, 8, 9, edited, SIZE_MAX};
    CHECK(set_states(t, 8, 10, 6, batch));
    /* The window of the last publication can fall beyond the current end after a
     * deletion. It asks for no page here and must leave the same gaps pending. */
    CHECK(set_states(t, 512, 514, 0, batch));
    size_t pending[2];
    CHECK(reuse_tuple(t[1].s, "pendingPages", pending, 2) == 2 && pending[0] && !pending[1]);
    /* A page asked for past the window, as Go to page asks: its own besides. */
    litryn_page_demand demand = windowed(8, 10, 0);
    demand.built[1] = (litryn_page_span){edited + 2, edited + 3};
    const size_t asked[] = {0, 1, 2, 3, 4, 5, 8, 9, edited, edited + 2, SIZE_MAX};
    CHECK(states_are(t, demand, asked, true));
    litryn_vector whole[2] = {0};
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    printf("PASS exact pages are the window, the edit's page, a batch's first pages, and "
           "pages taken whole%s\n",
           *before ? ", with a header on each" : "");
    return true;
}

#define A_HEADER "\\document(header:{Page \\page-number of the body})\n"

/* The page an edit is on is exact in every text on it, in one composed before the edited text too:
 * two stories side by side through twelve pages, a letter typed in either far from the window. The
 * second story's page asks the first, which that composition has passed, for one more. */
static bool an_edit_makes_its_page_exact_in_every_text(void)
{
    enum
    {
        PAGES = 12,
        LINES = 10 * PAGES
    };

    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(line,font-size:12pt,leading:18pt,space-before:0pt,"
                                "space-after:0pt)\n\\document(style:line)\n");
    for (size_t p = 0; p < PAGES; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "\\page(p%zu,width:6in,height:3in){"
                              "\\frame(a%zu,x:0.25in,y:0.25in,width:2.5in,height:2.5in)"
                              "\\frame(b%zu,x:3.25in,y:0.25in,width:2.5in,height:2.5in)}\n",
                              p, p, p);
    }
    for (char story = 'a'; story <= 'b'; ++story)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\story(%c,through:[", story);
        for (size_t p = 0; p < PAGES; ++p)
        {
            n += (size_t)snprintf(source + n, CAP - n, "%s%c%zu", p ? "," : "", story, p);
        }
        n += (size_t)snprintf(source + n, CAP - n, "]){");
        for (size_t k = 0; k < LINES; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n, "%s%c line %zu.", k ? "\n\n" : "", story, k);
        }
        n += (size_t)snprintf(source + n, CAP - n, "}\n");
    }
    for (char story = 'a'; story <= 'b'; ++story)
    {
        session t[2];
        CHECK(open_stopping(t, source, n, 2));
        char from[16], to[16];
        (void)snprintf(from, sizeof(from), "%c line 85.", story);
        (void)snprintf(to, sizeof(to), "%c line 85 Z.", story);
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 2, from, to, whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        /* Composed again only for the first story, which had left the page pending. */
        size_t stops[2] = {0};
        CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 2) == 2 && stops[1] == (story == 'b'));
        const size_t exact[] = {0, 1, 8, SIZE_MAX};
        CHECK(set_states(t, 0, 2, 0, exact));
        CHECK(completed_alike(t, whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(equals_cold(t[1].s, &t[1].report));
        session_close(&t[0]);
        session_close(&t[1]);
    }
    puts("PASS an edit makes its page exact in every text on it, and no page between");
    return true;
}

/* Whether the publications of a whole session and a stopped one agree on the lines there are: the
 * stopped one's indexes number and hold those of its exact pages alone, each page's as the whole
 * one's; and why each paragraph stands where it does is answered for every page. */
static bool lines_of_exact_pages(session t[2])
{
    litryn_native_edit_view views[2];
    litryn_vector reasons[2];
    litryn_vector whole;
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &views[i]) == LITRYN_OK &&
              litryn_editor_session_explain(t[i].s, t[i].report.revision, t[i].report.publication,
                                            NULL, SIZE_MAX, &reasons[i]) == LITRYN_OK);
        CHECK(i == 0 || snapshot_whole(&snap, &whole));
    }
    const size_t pages = views[0].pages;
    unsigned char states[64];
    CHECK(pages <= sizeof(states) && views[1].pages == pages && page_states(&whole, pages, states));
    size_t lines = 0;
    size_t pending = 0;
    for (size_t p = 0; p < pages; ++p)
    {
        const litryn_page_lines *of = &views[0].rows->pages[p];
        const litryn_page_lines *held = &views[1].rows->pages[p];
        CHECK(held->count == (states[p] & 1 ? of->count : 0));
        for (size_t i = 0; i < held->count; ++i)
        {
            litryn_line_box box = litryn_page_lines_box(of, p, i);
            const litryn_line_box is = litryn_page_lines_box(held, p, i);
            box.order = is.order; /* Counted among the lines there are. */
            CHECK(litryn_line_box_equal(is, box));
        }
        lines += held->count;
        pending += !(states[p] & 1);
    }
    CHECK(pending && lines == views[1].lines && lines < views[0].lines &&
          views[1].clusters < views[0].clusters);
    CHECK(reasons[0].length == reasons[1].length &&
          !memcmp(reasons[0].data, reasons[1].data, reasons[0].length) && reasons[0].length > 1000);
    litryn_vector_destroy(&whole);
    litryn_vector_destroy(&reasons[0]);
    litryn_vector_destroy(&reasons[1]);
    return true;
}

/* A pending page has its size alone (PUBLISHING "Pending pages"): after the last exact one and
 * between two, in the text's first pages and in others an edit gives it other frames or moves its
 * lines on. Verify refuses a page's unit kept wrongly. */
static bool pending_pages_hold_no_lines(void)
{
    enum
    {
        PAGES = 12
    };

    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,space-after:4pt)\n\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in){\\frame(left,x:0in,y:0in,width:0.5in,height:0.5in)"
        "\\frame(right,x:3.5in,y:0in,width:0.5in,height:0.5in)}\n"
        "\\story(side,through:[left]){A}\n"
        "\\paginate(body,width:4in,height:3in,margin:0.5in,columns:2){");
    for (size_t p = 1; p < PAGES; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\block(break-before:page){Page %zu.}\n\n", p);
        for (size_t k = 0; k < 11; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n, "Line %zu.\n\n", k);
        }
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 2) && lines_of_exact_pages(t));

    static const struct
    {
        const char *from[2], *to[2];
        size_t count;
    } steps[] = {{{"Page 1."}, {"Page 1 Z."}, 1},
                 {{"Last."}, {"Last Z."}, 1},
                 {{"[left]"}, {"[left,right]"}, 1},
                 {{"after:4pt", "Last Z."}, {"after:6pt", "Last ZZ."}, 2}};

    for (size_t k = 0; k < sizeof(steps) / sizeof(*steps); ++k)
    {
        some_pages(&t[1].native.demand, 2);
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(edits_all(&t[i], 1, steps[k].from, steps[k].to, steps[k].count, "pending pages"));
        }
        CHECK(lines_of_exact_pages(t));
        t[1].native.demand.some = false;
    }
    CHECK(litryn_editor_session_prepare(t[1].s, &t[1].report) == LITRYN_OK &&
          equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a pending page holds no line, and says why its paragraphs stand on it");
    return true;
}

/* A picture on a pending page stands nowhere yet, and neither do the words of an artwork used there
 * (litryn_native_scene.text_places): an edit passes both over, and once their pages are built they
 * stand where the whole session has them. */
static bool pending_pictures_stand_nowhere(void)
{
    static unsigned char fade[4096];
    size_t length = 0;
    CHECK(read_file("examples/resources/fade.png", fade, sizeof(fade), &length));
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\artwork(tag){\\frame(words,x:0in,y:0in,width:0.5in,height:0.25in){Tag}}\n"
        "\\paginate(body,width:4in,height:3in,margin:0.5in){Its tag \\tag is in the line.\n\n");
    for (size_t k = 0; k < 60; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu of the text.\n\n%s", k,
                              k == 30 ? "\\figure(far){\\image(\"images/a.png\",height:0.5in)}\n\n"
                                        "\\image(\"images/a.png\",height:0.25in,anchor:above)\n\n"
                                      : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "\\figure(tagged){\\tag}\n\nLast.}\n");
    CHECK(n < CAP);
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    cold_files[0] = (cold_file){"images/a.png", fade, length};
    cold_file_count = 1;
    CHECK(supply_all(t, 2, "images/a.png", fade, length));
    static const char *const typed[] = {"Paragraph 0 of", "Paragraph 0.\n\nMore of",
                                        "Paragraph 0.\n\nMore.\n\nMore of"};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 1, typed[k], typed[k + 1], whole));
        unsigned char states[64];
        const size_t pages = sections_pages(&whole[0]);
        CHECK(pages > 4 && pages <= sizeof(states) && sections_pages(&whole[1]) == pages &&
              page_states(&whole[1], pages, states) && (states[0] & 1) &&
              !(states[pages / 2] & 1) && !(states[pages - 1] & 1));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(completed_alike(t, whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(equals_cold(t[1].s, &t[1].report));
    }
    cold_file_count = 0;
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an edit passes over the pictures of pending pages beside an artwork's words");
    return true;
}

/* An object its text goes around stands where its line stood before that (LANGUAGE "Text wrap"). A
 * paragraph of three lines, with room for two, goes on to the next page whole, its object with it;
 * set around the object it has a line more, and two of its lines stand on the page before again. So
 * the object is painted under its page's text, and is while the page of its line is pending. */
static bool objects_past_their_lines_stand_under_text(void)
{
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n"
        "\\paginate(a,width:4in,height:3in,margin:0.5in){Typed here.\n\n");
    for (size_t k = 0; k < 13; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Before %zu.\n\n", k);
    }
    n += (size_t)snprintf(source + n, CAP - n,
                          "\\rectangle(anchor:free,x:0in,y:0in,width:1.5in,height:0.75in,"
                          "fill:black,wrap:bounds)\n");
    for (size_t k = 0; k < 15; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Word%zu%s", k, k < 14 ? " " : ".\n\n");
    }
    for (size_t k = 0; k < 20; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "After %zu.\n\n", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last.}\n");
    CHECK(n < CAP);
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    litryn_vector whole[2] = {0};
    static stopped_pages pages;
    t[1].native.demand.built[0].first = 2;
    CHECK(stopping_edit(t, 3, "Typed here.", "Typed Z here.", whole));
    t[1].native.demand.built[0].first = 0;
    CHECK(stopped_pages_of(whole, &whole[0], &pages) && pages.count > 3 && !pages.exact[1] &&
          pages.exact[2]);
    /* Two of its paragraph's lines stand with six others on the page before the object's, which is
     * the first to paint a shape. */
    const unsigned char *paint;
    size_t length;
    CHECK(page_paint(&whole[0], 2, &paint, &length));
    const char *shape = whole_find(&whole[0], whole[0].data, "<path data-graphic=");
    CHECK(shape > (const char *)paint && shape < (const char *)paint + length);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    litryn_live_snapshot snap;
    litryn_inspection_view view;
    litryn_inspection_work work;
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
          litryn_native_inspection_get(snap.inspection, &view, &work) == LITRYN_OK);
    size_t before = 0, line = SIZE_MAX;
    for (size_t i = 0; i < view.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        before += r.page == 1 && r.line != line;
        line = r.line;
    }
    CHECK(before == 8);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an object on the page after its line's stands under the text, that page pending");
    return true;
}

/* Whether a pending page of the second session stands before an exact one, and its stops are the
 * first's, whose pages are all exact. */
static bool stops_after_pending_pages(session t[2])
{
    litryn_vector whole;
    litryn_live_snapshot snap;
    unsigned char states[64];
    CHECK(litryn_editor_session_snapshot(t[1].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &whole));
    const size_t pages = sections_pages(&whole);
    CHECK(pages <= sizeof(states) && page_states(&whole, pages, states));
    litryn_vector_destroy(&whole);
    size_t p = 1;
    while (p < pages && ((states[p - 1] & 1) || !(states[p] & 1)))
    {
        ++p;
    }
    CHECK(p < pages && stops_found_by_place((session[2]){t[1], t[0]}, states));
    return true;
}

/* A call's empty input stands where the characters about it say. A pending page's are numbered and
 * have no places: whatever pages before, between and after the exact ones are pending, each empty
 * input on an exact one stands where the whole session has it. One the next paragraph's text begins
 * at has no place, be that on a pending page. */
static bool empty_inputs_stand_among_pending_pages(void)
{
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\command(said, takes: inline){return doc.content{'[', doc.forward(body), ']'}}\n"
        "\\command(more, takes: inline){return doc.content{'and', doc.forward(body)}}\n"
        "\\paginate(body,width:4in,height:3in,margin:0.5in){");
    for (size_t k = 0; k < 80; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu of the text%s\n\n", k,
                              k % 8 == 2 ? ", \\said{}." : ", \\more{}");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last \\said{}.}\n");
    CHECK(n < CAP);
    trust_sessions = true;
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    t[1].native.demand.built[0].first = 5;
    some_pages(&t[1].native.demand, 7);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(session_trust_now(t[i].s, ++t[i].sequence) &&
              litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
    }
    CHECK(stops_after_pending_pages(t));

    static const struct
    {
        const char *from, *to;
        size_t first, end; /* The window. */
    } edits[] = {{"Paragraph 58 of", "Paragraph 58x of", 5, 6},
                 {"Paragraph 58x of", "Paragraph 58 of", 11, 12},
                 {"Paragraph 0 of", "Paragraph 0.\n\nMore of", 3, 5}};

    litryn_vector whole[2] = {0};
    for (size_t k = 0; k < sizeof(edits) / sizeof(edits[0]); ++k)
    {
        t[1].native.demand.built[0].first = edits[k].first;
        CHECK(stopping_edit(t, edits[k].end, edits[k].from, edits[k].to, whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(stops_after_pending_pages(t));
    }
    t[1].native.demand.built[0].first = 0;
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    trust_sessions = false;
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an empty input on an exact page stands there whatever pages are pending");
    return true;
}

/* A box or a table broken across pages is open where it breaks (LANGUAGE §6, §8): a page in the
 * middle of it, alone asked for among pages whose lines a letter typed far before it left unplaced
 * (litryn_text_layout_request.places), paints as the whole session's does: a box of one paragraph
 * longer than any glyph run, one of paragraphs of one line, so that it breaks between two that
 * share no run, and a table of such rows. */
static bool broken_boxes_reach_their_other_pages(void)
{
    static const struct
    {
        const char *head, *apart, *tail;
        size_t each, words; /* `apart` after each of so many words. */
    } kinds[] = {{"\\block(boxed){", "", "}", 900, 900},
                 {"\\block(boxed){", "\n\n", "}", 1, 240},
                 {"\\table(stroke:1pt,column-widths:[1fr],cell-inset:4pt){\\row{", "}\n\\row{",
                  "}}", 1, 240}};

    for (size_t kind = 0; kind < sizeof(kinds) / sizeof(kinds[0]); ++kind)
    {
        size_t n = (size_t)snprintf(
            source, CAP,
            "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
            "\\style(boxed,base:basic,stroke:black,inset:4pt)\n\\document(style:basic)\n"
            "\\paginate(a,width:3in,height:2.5in,margin:0.25in){Typed here.\n\n");
        for (size_t k = 0; k < 24; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n, "Before %zu.\n\n", k);
        }
        n += (size_t)snprintf(source + n, CAP - n, "%s", kinds[kind].head);
        for (size_t k = 0; k < kinds[kind].words; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n, "Word%zu %s", k,
                                  k % kinds[kind].each == kinds[kind].each - 1 ? kinds[kind].apart
                                                                               : "");
        }
        n += (size_t)snprintf(source + n, CAP - n, "End.%s\n\n", kinds[kind].tail);
        for (size_t k = 0; k < 24; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n, "After %zu.\n\n", k);
        }
        n += (size_t)snprintf(source + n, CAP - n, "Last.}\n");
        session t[2];
        CHECK(open_stopping(t, source, n, 1));
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 1, "Typed here.", "Typed Z here.", whole));
        const size_t pages = sections_pages(&whole[0]);
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(pages > 24);
        const size_t middle = pages / 2;
        const char *const typed[] = {"Typed Z here.", "Typed ZZ here.", "Typed ZZZ here."};
        for (size_t k = 0; k < 2; ++k)
        {
            t[1].native.demand.built[0].first = middle + k;
            CHECK(stopping_edit(t, middle + k + 1, typed[k], typed[k + 1], whole));
            t[1].native.demand.built[0].first = 0;
            unsigned char states[512];
            CHECK(pages <= sizeof(states) && sections_pages(&whole[1]) == pages &&
                  page_states(&whole[1], pages, states) && (states[middle + k] & 1) &&
                  !(states[middle - 2] & 1) && !(states[middle + 3] & 1));
            const char *from[2] = {0};
            for (size_t p = 0; p < pages; ++p)
            {
                const unsigned char *x, *y;
                size_t xn, yn;
                CHECK(page_paint_from(&whole[0], &from[0], p, &x, &xn) &&
                      page_paint_from(&whole[1], &from[1], p, &y, &yn));
                CHECK(!(states[p] & 1) || (xn == yn && !memcmp(x, y, xn)));
            }
            litryn_vector_destroy(&whole[0]);
            litryn_vector_destroy(&whole[1]);
        }
        session_close(&t[0]);
        session_close(&t[1]);
    }
    puts("PASS a box and a table broken across pages are open there, their other pages pending");
    return true;
}

/* A pending page has no record of the rows a table repeats on it (PUBLISHING "Pending pages"),
 * though its lines are placed: the table begins on the edit's page and goes on over pages between
 * that and the one asked for, and neither has a band. */
static bool pending_pages_hold_no_repeated_row(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\paginate(a,width:3in,height:2.5in,margin:0.25in){Typed here.\n\n"
                                "\\table(header-rows:1){\\row{Head | One}\n");
    for (size_t k = 0; k < 60; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\row{Row %zu | words}\n", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n\n");
    for (size_t k = 0; k < 24; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "After %zu.\n\n", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last.}\n");
    CHECK(n < CAP);
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    litryn_vector whole[2] = {0};
    CHECK(stopping_edit(t, 1, "Typed here.", "Typed Z here.", whole));
    const size_t pages = sections_pages(&whole[0]);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(pages > 8);
    t[1].native.demand.built[0].first = pages - 1;
    CHECK(stopping_edit(t, pages, "Typed Z here.", "Typed ZZ here.", whole));
    t[1].native.demand.built[0].first = 0;
    unsigned char states[64];
    CHECK(pages <= sizeof(states) && page_states(&whole[1], pages, states) &&
          (states[pages - 1] & 1) && !(states[pages / 2] & 1));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    litryn_live_snapshot snap;
    litryn_inspection_view view;
    litryn_inspection_work work;
    CHECK(litryn_editor_session_snapshot(t[1].s, &snap) == LITRYN_OK &&
          litryn_native_inspection_get(snap.inspection, &view, &work) == LITRYN_OK);
    for (size_t i = 0; i < view.region_count; ++i)
    {
        litryn_inspection_region r;
        CHECK(litryn_native_inspection_region(snap.inspection, i, &r) == LITRYN_OK);
        CHECK((states[r.page] & 1) && r.edit_state != LITRYN_INSPECTION_EDIT_REPEATED);
    }
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a pending page has no record of the rows a table repeats on it");
    return true;
}

/* A source boundary can occur in two segments. A cell taken from the last index can start before
 * its chunk's old first position, even through zero. Check all closed ranges against the absolute
 * positions in capture order, including a stop with no source. */
static bool captured_stop_intervals(void)
{
    const size_t positions[][8] = {{6, 2, SIZE_MAX, 6, 6, 11, 11, 9},
                                   {6, 2, SIZE_MAX, 6, 6, 11, 2, 0}};
    const litryn_allocator a = litryn_allocator_system();
    const litryn_page_box paper = {.paper_width = 100,
                                   .paper_height = 100,
                                   .body_right = 100,
                                   .body_bottom = 100,
                                   .consumed_flow_extent = 100};
    const litryn_page_box boxes[2] = {paper, paper};
    litryn_native_edit_cell cells[4];
    litryn_native_edit_source sources[8];
    for (size_t i = 0; i < 4; ++i)
    {
        cells[i] = (litryn_native_edit_cell){.page = (litryn_u32)(i / 2),
                                             .line = (litryn_u32)(i / 2),
                                             .cluster = i,
                                             .start = i,
                                             .length = 1,
                                             .left = (litryn_i64)(10 * i),
                                             .right = (litryn_i64)(10 * i + 10),
                                             .bottom = 10};
    }
    for (size_t i = 0; i < 8; ++i)
    {
        sources[i] = (litryn_native_edit_source){.position = positions[0][i]};
    }
    litryn_native_edit_descriptors d = {.identity = {1, 1, 1, 1, 1, 12},
                                        .targets = 1,
                                        .pages = 2,
                                        .lines = 2,
                                        .clusters = 4,
                                        .cells = cells,
                                        .count = 4,
                                        .page_boxes = boxes,
                                        .sources = sources};
    const litryn_native_edit_limits limits = {.targets = 1,
                                              .stops = 8,
                                              .records = 64,
                                              .storage_bytes = 1u << 20,
                                              .visits = 1u << 12,
                                              .construction_visits = 1u << 16,
                                              .blank_cells = 1,
                                              .singleton_stops = 1,
                                              .gap_cells = 1,
                                              .without_movement = true,
                                              .without_points = true};
    litryn_native_edit_capture v = {.stop_count = 8};
    const litryn_native_stop_search search = {.capture = &v};
    CHECK(litryn_native_edit_create(a, &d, limits, &v.geometry) == LITRYN_OK);
    for (size_t moved = 0; moved < 2; ++moved)
    {
        if (moved)
        {
            size_t count;
            const litryn_native_edit_segment *g = litryn_native_edit_segments(v.geometry, &count);
            CHECK(count == 2);
            litryn_native_edit_part parts[3] = {
                {g[0], v.geometry, 0},
                {litryn_native_edit_segment_range(&g[1], 0, 1), v.geometry, 1},
                {litryn_native_edit_segment_range(&g[1], 1, 2), v.geometry, 1}};
            parts[2].segment.first_cell = 3;
            parts[2].segment.source -= 9;
            litryn_native_edit *again = NULL;
            d.cells = NULL;
            d.sources = NULL;
            CHECK(litryn_native_edit_assemble_pages(a, NULL, &d, parts, 3, limits, &again) ==
                  LITRYN_OK);
            litryn_native_edit_destroy(v.geometry);
            v.geometry = again;
        }
        for (size_t lo = 0; lo <= 12; ++lo)
        {
            for (size_t hi = lo; hi <= 13; ++hi)
            {
                const size_t to = hi == 13 ? SIZE_MAX : hi;
                litryn_native_stop_cursor cursor = litryn_native_stops_in(&search, lo, to);
                litryn_result r = LITRYN_OK;
                size_t stop;
                litryn_native_edit_source got;
                for (size_t i = 0; i < v.stop_count; ++i)
                {
                    const size_t pos = positions[moved][i];
                    if (pos != SIZE_MAX && lo <= pos && pos <= to)
                    {
                        CHECK(litryn_native_stop_next(&cursor, &r, &stop, &got));
                        CHECK(stop == i && got.position == pos);
                    }
                }
                CHECK(!litryn_native_stop_next(&cursor, &r, &stop, &got) && r == LITRYN_OK);
            }
        }
    }
    litryn_native_edit_capture_destroy(&v);
    return true;
}

/* A visual edit and its Undo on a fully published document. Every page is exact,
 * so an accidental walk of the complete capture grows with the page count. */
static bool relocation_reads_its_page(size_t pages)
{
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n\\paginate(a,width:3in,height:2.5in,margin:0.25in){");
    for (size_t k = 0; k < pages * 8; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sLine %03zu.", k ? "\n\n" : "", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    litryn_stage_work work = {0};
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    t.native.glyph_runs = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.retention_allocator = litryn_allocator_system();
    t.native.work = &work;
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    litryn_live_snapshot snap;
    litryn_native_edit_view view;
    CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK && view.pages == pages);
    char middle[32];
    snprintf(middle, sizeof(middle), "Line %03zu.", pages * 4 + 3);
    const size_t start = offset_of(t.s, middle);
    CHECK(start != SIZE_MAX);
    const litryn_editor_command place = {
        .revision = t.report.revision, .from = start + 2, .to = start + 2};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(t.s, &place, &receipt) == LITRYN_OK &&
          receipt.has_selection);
    litryn_editor_command command = {
        .kind = LITRYN_EDITOR_VISUAL_EDIT, .target = receipt.reveal, .text = "X", .length = 1};
    for (size_t step = 0; step < 2; ++step)
    {
        command.sequence = ++t.sequence;
        command.revision = t.report.revision;
        work = (litryn_stage_work){0};
        CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK);
        const size_t found = snapshot_count(&snap, "\"relocation\":[");
        CHECK(found && found != SIZE_MAX);
        /* Eight lines, ten characters each at most, plus gaps and an affinity retry.
         * The verification control reads every position alongside this search. */
        CHECK(work.relocation_stops && work.relocation_stops <= 400);
        CHECK(work.relocation_segments && work.relocation_segments <= 24);
        CHECK(bytes_contain(t.s, step ? middle : "LiXne"));
        command = (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO};
    }
    session_close(&t);
    printf("PASS relocation and Undo on %zu exact pages check only nearby stops\n", pages);
    return true;
}

/* A selection makes exact its two ends' pages and none between (PUBLISHING "Pending pages"): the
 * whole of 264 pages selected, its first and last pages exact, a publication with the window on the
 * first page makes exact those two alone, each painted as the whole session's, every page between
 * left pending; a letter typed over it leaves one page, exact. */
static bool a_selection_makes_its_ends_exact(void)
{
    enum
    {
        LINES = 8,
        PAGES = 264,
        PARAGRAPHS = PAGES * LINES
    };

    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,space-after:0pt)\n"
        "\\document(style:basic)\n\\paginate(a,width:3in,height:2.5in,margin:0.25in){");
    for (size_t k = 0; k < PARAGRAPHS; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sLine %zu.", k ? "\n\n" : "", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    const size_t ends[] = {0, PAGES - 1, SIZE_MAX};
    CHECK(set_states(t, PAGES - 1, PAGES, 1, ends));
    char last[16];
    snprintf(last, sizeof(last), "Line %d.", PARAGRAPHS - 1);
    const size_t from = offset_of(t[1].s, "Line 0."), to = offset_of(t[1].s, last) + strlen(last);
    litryn_editor_command select = {.revision = t[1].report.revision, .from = from, .to = to};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(t[1].s, &select, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection);
    CHECK(set_states(t, 0, 1, 0, ends));
    /* A letter over the selection, in both sessions. */
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_editor_source_change change = {from, to, "Z", 1};
        litryn_editor_command command = {.sequence = ++t[i].sequence,
                                         .revision = t[i].report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(litryn_editor_session_prepare(t[0].s, &t[0].report) == LITRYN_OK &&
          t[0].report.phase == LITRYN_LIVE_READY && t[0].report.status == LITRYN_OK);
    const size_t one[] = {0, SIZE_MAX};
    CHECK(set_states(t, 0, 1, 0, one));
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a selection over 264 pages makes exact the window and its two ends' pages alone");
    return true;
}

/* The page of the caret the last publication placed; SIZE_MAX without one. */
static size_t caret_page(session *t)
{
    litryn_live_snapshot snap;
    test_relocation at;
    litryn_native_edit_view cells;
    litryn_native_edit_stop stop;
    return litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
                   snapshot_relocation(&snap, &at) &&
                   litryn_native_edit_get(snap.interaction, &cells) == LITRYN_OK &&
                   litryn_native_edit_stop_get(snap.interaction, cells.identity, at.stop, &stop) ==
                       LITRYN_OK
               ? stop.page
               : SIZE_MAX;
}

/* Undo or Redo in both sessions, the whole one's published. */
static bool replayed(session t[2], bool redo)
{
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_editor_command replay = {.sequence = ++t[i].sequence,
                                              .revision = t[i].report.revision,
                                              .kind =
                                                  redo ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &replay, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        t[i].report.revision = receipt.update.revision;
    }
    return litryn_editor_session_prepare(t[0].s, &t[0].report) == LITRYN_OK;
}

/* A text stands behind the page it is moved before, and moved back by Undo: its caret stands at its
 * last word, whose page is exact wherever the view is. The view then brought to other pages leaves
 * those exact that the publication shown had, though that had the last
 * page of the text exact and only pages before it pending. */
static bool a_moved_view_keeps_the_exact_pages(void)
{
    static const char cover[] =
        "\\page(cover,width:3in,height:2.5in){\\frame(x:0.25in,y:0.25in,width:2in,height:1in)"
        "{Cover}}\n";
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,"
                                "space-after:0pt)\n\\document(style:basic)\n%s",
                                cover);
    const size_t before = n - strlen(cover);
    const size_t text = n;
    n += (size_t)snprintf(source + n, CAP - n,
                          "\\paginate(guide,width:3in,height:2.5in,margin:0.25in){");
    for (size_t k = 0; k < 64; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sLine %03zu.", k ? "\n\n" : "", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    const litryn_editor_source_change changes[] = {{before, before, source + text, n - text},
                                                   {text, n, "", 0}};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_editor_command move = {.sequence = ++t[i].sequence,
                                            .revision = t[i].report.revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = changes,
                                            .count = 2};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &move, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    CHECK(litryn_editor_session_prepare(t[0].s, &t[0].report) == LITRYN_OK);
    const size_t behind[] = {1, 2, SIZE_MAX};
    CHECK(exact_states(t, 1, 3, 0, behind));
    /* Undo with the last pages in view, which then goes to the text's first; Redo and Undo before
     * a page shows either; and Undo with the first pages in view: the caret is on the last page. */
    const size_t last[] = {7, 8, SIZE_MAX};
    const size_t both[] = {1, 2, 7, 8, SIZE_MAX};
    const size_t caret[] = {1, 2, 8, SIZE_MAX};
    CHECK(replayed(t, false) && caret_page(&t[0]) == 8);
    CHECK(exact_states(t, 7, 9, 0, last) && caret_page(&t[1]) == 8);
    CHECK(exact_states(t, 1, 3, 0, both) && caret_page(&t[1]) == 8);
    CHECK(replayed(t, true) && replayed(t, false) && caret_page(&t[0]) == 8);
    CHECK(exact_states(t, 1, 3, 0, both) && caret_page(&t[1]) == 8);
    CHECK(replayed(t, true) && caret_page(&t[0]) == 8); /* The cover's, the later of the two. */
    CHECK(exact_states(t, 1, 3, 0, caret) && caret_page(&t[1]) == 8);
    CHECK(replayed(t, false) && caret_page(&t[0]) == 8);
    CHECK(exact_states(t, 1, 3, 0, caret) && caret_page(&t[1]) == 8);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS Undo's caret stands at the last word of the text moved back wherever the view is, "
         "and a view brought to other pages leaves the exact ones so");
    return true;
}

/* A text that reads a style's option in error is kept by no store, so every publication lays it out
 * anew: the pages exact stay so all the same as the view goes on. */
static bool a_text_in_error_keeps_its_exact_pages(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,"
                                "space-after:0pt)\n\\style(loud,font-weight:red)\n"
                                "\\document(style:basic)\n"
                                "\\paginate(guide,width:3in,height:2.5in,margin:0.25in){");
    for (size_t k = 0; k < 64; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Line \\format(loud){%03zu}.\n\n", k);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    const size_t exact[][4] = {{0, 6, SIZE_MAX}, {0, 3, 6, SIZE_MAX}};
    CHECK(set_states(t, 6, 7, 0, exact[0]));
    CHECK(set_states(t, 3, 4, 0, exact[1]));
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a text no store keeps has the pages exact that the publication before it had");
    return true;
}

/* Any number of blank lines stand at one place of the text. An edit there makes exact the pages of
 * the words on both sides and of the first and the last blank line; the others stay pending. So
 * does one behind the last of them, at the text's end. */
static bool blank_lines_stay_pending_beside_an_edit(void)
{
    enum
    {
        LINES = 16, /* On two pages. */
        PAGES = 12
    };

    static const size_t blanks[2] = {40, 23};
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,"
                                "space-after:0pt)\n\\document(style:basic)\n"
                                "\\paginate(guide,width:3in,height:2.5in,margin:0.25in){");
    for (size_t part = 0; part < 2; ++part)
    {
        for (size_t k = 0; k < LINES + blanks[part]; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n, part || k ? "\n\n" : "");
            n += k < LINES ? (size_t)snprintf(source + n, CAP - n, "Line %zu%02zu.", part, k)
                           : (size_t)snprintf(source + n, CAP - n, "\\blankline");
        }
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 1));

    /* The pages made exact by the first stand as the last capture has them at the second. */
    static const struct
    {
        const char *at, *typed, *exact;
    } edits[] = {{"Line 015.", "x", "111000110000"},
                 {"\\blankline}", "\n\n\\blankline", "111000111101"}};

    litryn_live_snapshot snap;
    litryn_vector was = {0};
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &was));
    for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
    {
        static stopped_pages pages;
        litryn_vector whole[2] = {0};
        CHECK(
            stopping_change(t, 1, edits[e].at, strlen(edits[e].at) - e, 0, edits[e].typed, whole));
        CHECK(stopped_pages_of(whole, &was, &pages) && pages.count == PAGES);
        for (size_t p = 0; p < PAGES; ++p)
        {
            CHECK(pages.exact[p] == (edits[e].exact[p] == '1'));
        }
        litryn_vector_destroy(&was);
        litryn_vector_destroy(&whole[1]);
        was = whole[0];
    }
    litryn_vector_destroy(&was);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an edit beside blank lines on many pages leaves those between pending");
    return true;
}

/* A source's page found from its chunks' reaches equals the one every mapping gives (the verify
 * control compares them on each publication): edits in a heading numbered and referred to, prose,
 * emphasis, a footnote, numbered and nested list items, \verb, a link and \verbatim, each the
 * edit's end and the caret, while the later pages stay pending; then completion equals the whole
 * session's, and a cold build. */
static bool source_pages_by_reach(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(for: \\heading, numbering: arabic)\n\\paginate(body){\n");
    const size_t blocks = 30;
    for (size_t b = 0; b < blocks; ++b)
    {
        n += (size_t)snprintf(
            source + n, CAP - n,
            "\\heading(s%zu){Section m%02zua heading}\n"
            "Prose m%02zub with \\emph{m%02zuc emphasis}, a note\\footnote{Note m%02zud text.} and "
            "\\ref(s%zu), and \\link(s%zu){m%02zue link}, then enough words for the line to wrap "
            "across the width of its page.\n\n"
            "\\list(kind: numbered){\\item{Item m%02zuf text.}\\item{Second "
            "\\list{\\item{Nested m%02zug.}}}}\n"
            "Run \\verb{m%02zuh --help} first, then words enough to wrap again across the page "
            "and fill it, m%02zui at the end.\n\n"
            "\\verbatim{m%02zuj literal}\n\n",
            b, b, b, b, b, b, b, b, b, b, b, b, b);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 1));
    size_t edits = 0;
    for (size_t b = 0; b < blocks; b += 4)
    {
        for (char c = 'a'; c <= 'j'; ++c)
        {
            char from[8], to[8];
            snprintf(from, sizeof(from), "m%02zu%c", b, c);
            snprintf(to, sizeof(to), "m%02zu%cZ", b, c);
            litryn_vector whole[2] = {0};
            CHECK(stopping_edit(t, 1, from, to, whole));
            const size_t pages = sections_pages(&whole[0]);
            unsigned char states[64];
            CHECK(pages > 6 && pages <= sizeof(states) && page_states(&whole[1], pages, states));
            CHECK(states[0] == 1);
            litryn_vector_destroy(&whole[0]);
            litryn_vector_destroy(&whole[1]);
            ++edits;
        }
    }
    litryn_vector whole[2] = {0};
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    printf("PASS a source's page by its chunks' reaches equals every mapping's, over %zu edits\n",
           edits);
    return true;
}

/* The exact pages are the viewport's, the edit's end's and the caret's (PUBLISHING "Pending
 * pages"): an edit far past the viewport makes its page exact and leaves the others pending; in two
 * texts, each on its own pages, those of the text it leaves alone stay as they were and nothing is
 * composed again. */
static bool exact_pages_follow_the_edit(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    litryn_vector was = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &was));
    const size_t pages = sections_pages(&was);
    CHECK(pages >= 6);
    static const char added[] = "Added words that make the paragraph longer by more than two whole "
                                "lines of its page, so that every later line moves down. ";
    char at[32];
    snprintf(at, sizeof(at), "Paragraph %d ", 90);
    litryn_vector whole[2] = {0};
    char to[256];
    snprintf(to, sizeof(to), "%s%s", at, added);
    CHECK(stopping_edit(t, 1, at, to, whole));
    static stopped_pages left;
    CHECK(stopped_pages_of(whole, &was, &left) && left.count == pages);
    size_t changed = 0;
    while (changed < pages && !left.changed[changed])
    {
        ++changed;
    }
    /* The caret ends the added words: on the first page they changed, or the next. */
    CHECK(changed > 1 && changed + 1 < pages && left.exact[changed] + left.exact[changed + 1]);
    size_t exact = 0;
    for (size_t p = 0; p < pages; ++p)
    {
        /* Those before the change are taken whole, those past its end pending. */
        CHECK(p < changed ? left.exact[p] : p <= changed + 2 || !left.exact[p]);
        exact += left.exact[p];
    }
    size_t stops[3] = {0};
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && stops[0] == pages - exact &&
          !stops[1] && !stops[2]);
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    /* Within the viewport, the viewport decides. */
    size_t stop = 0;
    CHECK(stopping_edit(t, pages - 1, "Paragraph 1 ", "Paragraph one ", whole));
    CHECK(stopped_at(whole, &was, &stop, &changed) && stop == pages - 1);
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    session_close(&t[0]);
    session_close(&t[1]);
    litryn_vector_destroy(&was);

    /* Two texts, each on its own pages: the first is kept stopped where an edit in it left it, and
     * an edit far into the second asks for none of the first's pages. */
    n = (size_t)snprintf(source, CAP, "\\paginate(first,margin:0.75in){");
    for (size_t p = 0; p < 50; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "First text, paragraph %zu, has enough words to wrap across several "
                              "lines of its page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n,
                          "End of the first.}\n\\paginate(second,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Second text, paragraph %zu, has enough words to wrap across "
                              "several lines of its page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "End of the second.}\n");
    CHECK(open_stopping(t, source, n, 0));
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &was));
    /* Three lines added, so that every later line of the first text moves and its later pages are
     * pending; the second text's, which the edit leaves as they were, are exact. */
    static const char lengthened[] =
        "paragraph 0, with words added that make it longer by three lines of its page, so that "
        "every later line of the first text moves down and each of its later pages changes, "
        "while the text still ends on the page it ended on before, with room to spare there,";
    CHECK(stopping_edit(t, 1, "paragraph 0,", lengthened, whole));
    CHECK(stopped_pages_of(whole, &was, &left));
    size_t first = left.count; /* The first text's pages, the last of them changed too. */
    while (first && !left.changed[first - 1])
    {
        --first;
    }
    CHECK(first > 2 && first < left.count);
    for (size_t p = 0; p < left.count; ++p)
    {
        CHECK(left.exact[p] == (!p || p >= first));
    }
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && stops[0] == first - 1 &&
          !stops[1] && !stops[2]);
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    /* Five lines added: every later line of the second text moves down, past any room a page
     * foot keeps. */
    CHECK(stopping_edit(t, 1, "Second text, paragraph 60,",
                        "Second text, paragraph 60, with words added that make it longer by five "
                        "lines of its page, so that every later line of the second text moves "
                        "down past whatever room the foot of its page keeps, and each later page "
                        "changes, while the text still ends on its last page; these words go on "
                        "for a while longer to fill the five lines that the edit adds to it, and "
                        "then a few more words to be sure of it,",
                        whole));
    CHECK(stopped_pages_of(whole, &was, &left));
    for (changed = first; changed < left.count && !left.changed[changed]; ++changed)
    {
        CHECK(left.exact[changed]); /* The second text's before the edit, taken whole. */
    }
    CHECK(changed > first && changed + 1 < left.count &&
          left.exact[changed] + left.exact[changed + 1]);
    for (size_t p = 0; p < left.count; ++p)
    {
        CHECK(!left.exact[p] || !p || (p >= first && p <= changed + 2));
    }
    CHECK(left.exact[0] && reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && !stops[1] &&
          !stops[2]);
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    /* Made whole again, it equals a cold open. */
    CHECK(stopping_edit(t, 0, lengthened, "paragraph 0,", whole));
    CHECK(stopped_at(whole, &was, &stop, &changed) && stop == sections_pages(&was));
    CHECK(equals_cold(t[1].s, &t[1].report));
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS exact pages are the viewport's, the edit's and the caret's; a text left alone keeps "
         "its own");
    return true;
}

/* An edit after a note's mark, with the first two pages in view (PUBLISHING "Pending pages"): the
 * mark's paragraph runs on past its page, and the page made exact for the edit at its end is that
 * end's, not the page of the mark's note body (which the realization lays after the text), so a
 * reveal of it finds its stop at once; the last page stays pending, a reveal there is refused
 * naming it until a publication asks for it, and completed, the session equals a cold open. */
static bool exact_pages_follow_an_edit_after_a_note(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        char note[64] = "";
        if (p % 3 == 0)
        {
            snprintf(note, sizeof(note), "\\footnote{Note %zu.}", p);
        }
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body%s has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.",
                              p, note);
        for (size_t k = 0; p == 60 && k < 60; ++k)
        {
            n += (size_t)snprintf(source + n, CAP - n,
                                  " Its sentence %zu goes on to carry the paragraph past its page.",
                                  k);
        }
        n += (size_t)snprintf(source + n, CAP - n, "%s\n\n", p == 60 ? " End of sixty." : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    for (size_t i = 0; i < 2; ++i)
    {
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].native.reuse_plans = true;
        t[i].native.update_sections = true;
        t[i].native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        t[i].native.glyph_runs = true;
        t[i].native.publication_reuse =
            i ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t[i].native.retention_allocator = litryn_allocator_system();
        some_pages(&t[i].native.demand, i ? 2 : 0);
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, source, n, NULL, 0, NULL,
                                                      &t[i].s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
    }
    litryn_vector whole[2] = {0};
    CHECK(stopping_edit(t, 2, " End of sixty.", " Z End of sixty.", whole));
    const size_t pages = sections_pages(&whole[0]);
    unsigned char states[64];
    CHECK(pages >= 6 && pages <= sizeof(states) && sections_pages(&whole[1]) == pages &&
          page_states(&whole[1], pages, states));
    CHECK((states[0] & 1) && (states[1] & 1) && !(states[pages - 1] & 1));
    /* The caret after the Z: its page exact, its stop found without a page asked for. */
    const size_t at = offset_of(t[1].s, " Z End of sixty.");
    CHECK(at != SIZE_MAX);
    const litryn_editor_command command = {
        .revision = t[1].report.revision, .from = at + 2, .to = at + 2};
    litryn_editor_receipt receipt = {0};
    CHECK(litryn_editor_session_reveal(t[1].s, &command, &receipt) == LITRYN_OK &&
          receipt.has_selection && !receipt.reveal_page);
    /* A place on the last page, pending: the reveal is refused naming that page, which a
     * publication asking for it alone makes exact, and the same reveal then finds the place. */
    const size_t last = offset_of(t[1].s, "Last of it.");
    CHECK(last != SIZE_MAX);
    const litryn_editor_command far = {
        .revision = t[1].report.revision, .from = last + 2, .to = last + 2};
    receipt = (litryn_editor_receipt){0};
    CHECK(litryn_editor_session_reveal(t[1].s, &far, &receipt) != LITRYN_OK &&
          receipt.reveal_page == pages);
    some_pages(&t[1].native.demand, 2);
    t[1].native.demand.built[1].first = pages - 1;
    t[1].native.demand.built[1].end = pages;
    CHECK(litryn_editor_session_prepare(t[1].s, &t[1].report) == LITRYN_OK &&
          t[1].report.phase == LITRYN_LIVE_READY && t[1].report.status == LITRYN_OK);
    t[1].native.demand = (litryn_page_demand){0};
    receipt = (litryn_editor_receipt){0};
    CHECK(litryn_editor_session_reveal(t[1].s, &far, &receipt) == LITRYN_OK &&
          receipt.has_selection && !receipt.reveal_page);
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(completed_alike(t, whole));
    CHECK(equals_cold(t[1].s, &t[1].report));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an edit after a note's mark makes its own page exact, not its note body's");
    return true;
}

/* A reveal at a story's very end, its last page left pending (PUBLISHING "Pending pages"): it is
 * refused naming that page, a publication asking for that page alone makes it exact, and the same
 * reveal then selects the end, under verify as the walk of every stop finds it; completed, the
 * session equals a cold open. */
static bool pending_story_end(size_t n, size_t end)
{
    for (int verify = 0; verify < 2; ++verify)
    {
        session t = {0};
        t.native = session_native;
        t.native.reuse_plans = true;
        t.native.update_sections = true;
        t.native.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
        t.native.glyph_runs = true;
        t.native.publication_reuse =
            verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
        t.native.retention_allocator = litryn_allocator_system();
        some_pages(&t.native.demand, 1);
        t.policy = session_policy();
        t.policy.native = &t.native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                      source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK && view.pages > 2);
        const size_t pages = view.pages;
        const litryn_editor_command at = {.revision = t.report.revision, .from = end, .to = end};
        litryn_editor_receipt receipt = {0};
        CHECK(litryn_editor_session_reveal(t.s, &at, &receipt) != LITRYN_OK &&
              receipt.reveal_page == pages);
        t.native.demand.built[1].first = pages - 1;
        t.native.demand.built[1].end = pages;
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        t.native.demand.built[1] = (litryn_page_span){0};
        receipt = (litryn_editor_receipt){0};
        CHECK(litryn_editor_session_reveal(t.s, &at, &receipt) == LITRYN_OK &&
              receipt.has_selection && !receipt.reveal_page && receipt.selection_from == end &&
              receipt.selection_to == end);
        t.native.demand.some = false;
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
        CHECK(equals_cold(t.s, &t.report));
        session_close(&t);
    }
    return true;
}

static bool a_reveal_at_a_story_end_asks_its_page(void)
{
    const size_t header =
        (size_t)snprintf(source, CAP,
                         "\\document(width: 6in, height: 4in, margin: 0.5in, font-size: "
                         "14pt, hyphenate: false)\n\\paginate(story){");
    size_t n = header;
    n += (size_t)snprintf(source + n, CAP - n, "Alpha opens the story.");
    for (size_t p = 1; p <= 40; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\n\nParagraph %zu holds a line.", p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "\n\nOmega ends it.}\n");
    CHECK(pending_story_end(n, n - 2));
    /* Ask for the last marker first. Every line has the same logical position. */
    n = header;
    for (size_t p = 0; p < 70; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "\\blankline\n\n");
    }
    const size_t marker = n;
    n += (size_t)snprintf(source + n, CAP - n, "\\blankline}\n");
    CHECK(pending_story_end(n, marker));
    puts("PASS a reveal at a story's end asks for its pending page, then selects the end");
    return true;
}

/* A page past the stop that the capture takes whole from an exact page of the last one is exact too
 * (PUBLISHING "Pending pages"): a character typed in place leaves no page pending; one typed while
 * pages are pending leaves them so, and the completion that follows equals a cold open. */
/* An edit far past the viewport whose changed lines come back in step before the text's end leaves
 * no page pending (PUBLISHING "Pending pages"): in a paragraph that runs on to the next page, words
 * its last line takes in change the edit's page and the next one, and every later page is taken
 * whole. Each paragraph sets four lines, so that, two kept on each side of a split, one runs on at
 * every other page. */
static bool a_paragraph_over_two_pages_leaves_none_pending(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 120; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then it goes on with more words, "
                              "so that it takes four or five lines of its page and now and then "
                              "runs on from the foot of one page to the head of the next one. It "
                              "ends with a few words more, as many as its last line takes.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    litryn_vector was = {0};
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &was));
    const size_t pages = sections_pages(&was);
    CHECK(pages >= 6);
    size_t over = 0;
    for (int p = 99; p >= 60; --p)
    {
        char from[32], to[48];
        snprintf(from, sizeof(from), "Paragraph %d of", p);
        snprintf(to, sizeof(to), "Paragraph %d, then, of", p);
        litryn_vector whole[2] = {0};
        size_t stop = 0, changed = 0, stops[3] = {0};
        CHECK(stopping_edit(t, 1, from, to, whole));
        CHECK(stopped_at(whole, &was, &stop, &changed) && changed < pages && stop == pages);
        CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && !stops[0]);
        /* Counted when the next page changed too and a page after it is left as it was. */
        const unsigned char *a, *b;
        size_t an, bn;
        if (changed + 2 < pages)
        {
            CHECK(page_paint(&whole[0], changed + 1, &a, &an) &&
                  page_paint(&was, changed + 1, &b, &bn));
            over += an != bn || memcmp(a, b, an);
        }
        litryn_vector_destroy(&was);
        litryn_vector_destroy(&whole[1]);
        was = whole[0];
    }
    CHECK(over > 0);
    CHECK(equals_cold(t[1].s, &t[1].report));
    litryn_vector_destroy(&was);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS words a paragraph over two pages takes in leave no page pending");
    return true;
}

/* Values a text reads (`\\let`) change with an edit that leaves its later pages pending: the
 * completion evaluates the text from the capture before that edit, made with the values as they
 * were, and makes again all that reads them. */
static bool a_completion_reads_changed_values(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\let(inset: 10mm)\n\\let(tone: red)\n"
                                "\\let(edition: \"third edition\")\n"
                                "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "%sParagraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.%s\n\n",
                              p % 3 ? "" : "\\block(start-indent: inset){\\color(tone){", p,
                              p % 3 ? "" : "} The \\edition.}");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    static const char *const values[][2] = {{"inset: 10mm", "inset: 16mm"},
                                            {"tone: red", "tone: blue"},
                                            {"third edition", "fourth, enlarged edition"},
                                            {"let(edition:", "let(editions:"},
                                            {"let(editions:", "let(edition:"},
                                            {"\"fourth, enlarged edition\"", "2pt"},
                                            {"2pt", "\"third edition\""},
                                            {"inset: 16mm", "inset: 12mm"}};
    for (size_t k = 0; k < sizeof(values) / sizeof(*values); ++k)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 1, values[k][0], values[k][1], whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        size_t stops[3] = {0};
        CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3 && stops[0]);
        CHECK(completed_alike(t, whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        CHECK(equals_cold(t[1].s, &t[1].report));
    }
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS a completion after an edit of a value the text reads equals the whole session's");
    return true;
}

/* The pages an edit left pending are completed, as the editor asks once typing rests, and the next
 * edit still shapes and searches its own paragraphs alone: what the completion's layout read stands
 * for the text the edit left. */
static bool an_edit_after_a_completion_makes_its_own_paragraphs(void)
{
    /* A page takes every line it has room for, so one line more moves each later page's end. */
    size_t n = (size_t)snprintf(
        source, CAP, "\\document(orphans: 1, widows: 1)\n\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 90; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    /* An Enter, one more, a letter, a Backspace joining what the first Enter split. */
    static const char *const edits[][2] = {
        {"Paragraph 4 of the body", "Paragraph 4\n\nof the body"},
        {"Paragraph 7 of the body", "Paragraph 7\n\nof the body"},
        {"Paragraph 9 of", "Paragraphs 9 of"},
        {"Paragraph 4\n\nof the body", "Paragraph 4 of the body"},
        {"Paragraph 11 of", "Paragraphs 11 of"}};
    size_t completions = 0;
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 1, edits[k][0], edits[k][1], whole));
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        size_t shaped[2] = {0};
        size_t plans[6] = {0};
        size_t stops[3] = {0};
        CHECK(reuse_tuple(t[1].s, "shapeReuse", shaped, 2) == 2 &&
              reuse_tuple(t[1].s, "planReuse", plans, 6) == 6 &&
              reuse_tuple(t[1].s, "pendingPages", stops, 3) == 3);
        if (shaped[0] > 2 || plans[1] > 2)
        {
            fprintf(stderr, "edit %zu after %zu completions: %zu paragraphs shaped, %zu searched\n",
                    k, completions, shaped[0], plans[1]);
        }
        CHECK(shaped[0] && shaped[0] <= 2 && plans[1] <= 2);
        if (stops[0])
        {
            CHECK(completed_alike(t, whole));
            litryn_vector_destroy(&whole[0]);
            litryn_vector_destroy(&whole[1]);
            ++completions;
        }
        CHECK(equals_cold(t[1].s, &t[1].report));
    }
    CHECK(completions >= 3);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS an edit after a completion makes its own paragraphs alone");
    return true;
}

/* Page `view` in view and three on each side of it kept, with pages [list, list_end); `complete`:
 * those are built, as a completion asks. */
static litryn_page_demand near_view(size_t view, size_t list, size_t list_end, bool complete)
{
    const litryn_page_span kept = {view > 3 ? view - 3 : 0, view + 4};
    const litryn_page_span listed = {list, list_end};
    return (litryn_page_demand){.some = true,
                                .built = {complete ? kept : (litryn_page_span){view, view + 1},
                                          complete ? listed : (litryn_page_span){0}},
                                .kept = {kept, listed}};
}

/* `from` is replaced by `to` in both sessions, and the whole one's published. */
static bool both_edited(session t[2], const char *from, const char *to)
{
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t at = position_of(t[i].s, from);
        CHECK(at != SIZE_MAX);
        const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
        const litryn_editor_command edit = {.sequence = ++t[i].sequence,
                                            .revision = t[i].report.revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        t[i].report.revision = receipt.update.revision;
    }
    return litryn_editor_session_prepare(t[0].s, &t[0].report) == LITRYN_OK;
}

/* Two texts, every page of them exact, `before` them a header or nothing. An edit leaves exact the
 * pages kept near the view alone, of the text it is in and of the other, whose pages all stand far
 * from it; a view brought elsewhere has its own page and the edit's, a completion the pages near
 * it and those a list shows. A page let go is painted as it last was, and holds nothing. */
static bool pages_far_from_the_view_are_let_go(const char *before)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "%s\\style(basic,font-size:12pt,leading:18pt,space-before:0pt,"
                                "space-after:0pt)\n",
                                before);
    static const size_t lines[] = {240, 80};
    for (size_t k = 0; k < 2; ++k)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "\\paginate(text%zu,style:basic,width:3in,height:2.5in,"
                              "margin:0.25in){",
                              k);
        for (size_t i = 0; i < lines[k]; ++i)
        {
            n += (size_t)snprintf(source + n, CAP - n, "%s%s %03zu.", i ? "\n\n" : "",
                                  k ? "Other" : "Line", i);
        }
        n += (size_t)snprintf(source + n, CAP - n, "}\n");
    }
    CHECK(n < CAP);
    session t[2];
    CHECK(open_stopping(t, source, n, 0));
    const size_t whole_bytes = t[1].memory.live_bytes;

    enum
    {
        /* Seven lines a page. The page typed on, exact whatever the view; the last two of the first
         * text and the first of the other. */
        V = 17,
        LIST = 33
    };

    CHECK(both_edited(t, "Line 121.", "Linex 121."));
    const size_t typed[] = {V - 3, V - 2, V - 1, V, V + 1, V + 2, V + 3, SIZE_MAX};
    CHECK(states_are(t, near_view(V, 0, 0, false), typed, false));
    /* Forty pages are let go. */
    CHECK(t[1].memory.live_bytes + (size_t)40 * 8192 < whole_bytes);
    const size_t elsewhere[] = {5, V, SIZE_MAX};
    CHECK(states_are(t, near_view(5, 0, 0, false), elsewhere, false));
    const size_t completed[] = {2, 3, 4, 5, 6, 7, 8, V, SIZE_MAX};
    CHECK(states_are(t, near_view(5, 0, 0, true), completed, false));
    /* Every later line moves: no page but the one typed on is known to stand. */
    CHECK(both_edited(t, "Linex 121.", "Linex 121.\n\nMore."));
    const size_t alone[] = {V, SIZE_MAX};
    CHECK(states_are(t, near_view(V, 0, 0, false), alone, false));
    CHECK(states_are(t, near_view(V, 0, 0, true), typed, false));
    /* A list of pages shows two of the first text and one of the other. */
    const size_t listed[] = {V - 3, V - 2, V - 1,    V,        V + 1,   V + 2,
                             V + 3, LIST,  LIST + 1, LIST + 2, SIZE_MAX};
    CHECK(states_are(t, near_view(V, LIST, LIST + 3, true), listed, false));
    CHECK(both_edited(t, "More.", "Morex.") &&
          states_are(t, near_view(V, LIST, LIST + 3, false), listed, false));
    litryn_vector whole[2] = {0};
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    CHECK(!t[1].memory.live_count && !t[1].memory.metadata_error);
    puts("PASS pages far from the view keep their paint alone");
    return true;
}
#endif
