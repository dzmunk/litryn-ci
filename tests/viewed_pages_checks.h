#ifndef LITRYN_VIEWED_PAGES_CHECKS_H
#define LITRYN_VIEWED_PAGES_CHECKS_H
/* Included by test_publication_locality.c after its session fixtures, which it reads: the pages a
 * view, a completion and an edit at the end keep exact. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* A split leaves the later pages pending. Complete some of them, type a letter,
 * then complete the rest in batches. The next edit must match the same pages
 * as a fresh session on the same text. */
static bool completed_pages_match_after_another_edit(void)
{
    static const char words[] =
        "Typography begins with words and spaces. A paragraph can choose its lines together so "
        "that a short word on one line leaves more room for the next sentence. The native engine "
        "measures every glyph from the supplied font.";
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,language:\"en-us\",align:justify,"
        "hyphenate:true)\n\\document(style:basic)\n"
        "\\paginate(text,margin:(top:0.75in,right:1in,bottom:0.75in,left:1in)){\n\n");
    for (size_t i = 0; i < 160; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "Paragraph %zu. %s\n\n", i, words);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    session t;
    CHECK(window_open(&t, source, n));
    size_t pending, matched, pages[7] = {0};
    CHECK(window_edit(&t, "Paragraph 0. Typography", 12, 0, "\n\n"));
    CHECK(window_prepare(&t, 2, 0, &pending, &matched) && pending > 4);
    CHECK(window_prepare(&t, 2, 4, &pending, &matched) && pending);
    CHECK(window_edit(&t, "Paragraph 1. Typography", 0, 2, "Q"));
    CHECK(window_prepare(&t, 2, 0, &pending, &matched) && pending);
    CHECK(reuse_tuple(t.s, "pageReuse", pages, 7) == 7 && pages[6] == pending);
    for (size_t prefix = 8; pending; prefix *= 2)
    {
        CHECK(window_prepare(&t, 2, prefix, &pending, &matched));
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t.s, &length);
    session u;
    CHECK(window_open(&u, (const char *)bytes, length));
    size_t results[2][2];
    session *both[2] = {&t, &u};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(window_edit(both[i], "Paragraph 0.", 0, 0, "\\blankline\n\n"));
        CHECK(window_prepare(both[i], 2, 0, &results[i][0], &results[i][1]));
        CHECK(equals_cold(both[i]->s, &both[i]->report));
    }
    if (results[0][0] != results[1][0] || results[0][1] != results[1][1])
        fprintf(stderr, "after completion: pending %zu and %zu, matched %zu and %zu\n",
                results[0][0], results[1][0], results[0][1], results[1][1]);
    CHECK(results[0][0] == results[1][0] && results[0][1] == results[1][1] && results[0][1] > 4);
    session_close(&t);
    session_close(&u);
    puts("PASS after completing pending pages, another edit matches the same pages as in a fresh "
         "session");
    return true;
}

static bool window_pages(const session *t, size_t *pages)
{
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &whole));
    *pages = sections_pages(&whole);
    litryn_vector_destroy(&whole);
    return true;
}

/* A view past the text's last page, as an edit that shortens the text leaves it, makes no page of
 * the text exact: the publication that checks its own work takes that for what it is, and a
 * completion makes every page exact. */
static bool a_view_past_the_text_makes_no_page_exact(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(basic,font-size:18pt)\n\\document(style:basic)\n"
                                "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 100; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has enough words to wrap across several "
                              "lines of its generated page, and then a few more words.\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t;
    CHECK(window_open(&t, source, n));
    size_t pages, fewer, pending, matched;
    CHECK(window_pages(&t, &pages) && pages > 3);
    CHECK(window_edit(&t, "font-size:18pt", 10, 4, "9pt"));
    t.native.demand.built[0].first = pages - 1;
    CHECK(window_prepare(&t, pages, 0, &pending, &matched));
    CHECK(window_pages(&t, &fewer) && fewer < pages && pending == fewer);
    t.native.demand.built[0].first = 0;
    CHECK(window_prepare(&t, 0, 0, &pending, &matched) && !pending);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    puts("PASS a view past the text's end leaves every page to its completion, and checks alike");
    return true;
}

/* A paragraph split that brings a new last page (PUBLISHING "Pending pages"): the composition at
 * the last page count shows the count is not exact, and the one at the new count is the edit's
 * splice still, in the whole session and in the stopped one, whose pages past the view stay
 * pending. On completion each equals a cold build. */
static bool a_new_last_page_takes_the_splice(void)
{
    size_t n = (size_t)snprintf(source, CAP, "\\paginate(body,margin:0.75in){");
    for (size_t p = 0; p < 40; ++p)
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
    litryn_vector_destroy(&was);
    size_t keys = 0;
    for (bool added = false; !added; ++keys)
    {
        CHECK(keys < 60);
        litryn_vector whole[2] = {0};
        CHECK(stopping_change(t, 1, "Paragraph 1 of", 0, 0, "Z\n\n", whole));
        added = sections_pages(&whole[0]) > pages;
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        for (size_t i = 0; added && i < 2; ++i)
        {
            size_t edits[19] = {0}, reuse[7] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", edits, 19) == 19);
            CHECK(edits[8 + LITRYN_PARAGRAPH_SPLICE_TAKEN] == 1);
            CHECK(reuse_tuple(t[i].s, "pageReuse", reuse, 7) == 7 && (reuse[6] != 0) == (i == 1));
        }
    }
    litryn_vector whole[2] = {0};
    CHECK(completed_alike(t, whole));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(equals_cold(t[0].s, &t[0].report));
    CHECK(equals_cold(t[1].s, &t[1].report));
    session_close(&t[0]);
    session_close(&t[1]);
    printf("PASS the split that brings a new last page (key %zu) is the edit's splice\n", keys);
    return true;
}

static bool taken_pages_stay_exact(void)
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
    litryn_vector whole[2] = {0};
    size_t stop = 0, changed = 0;
    size_t stops[4] = {0};
    /* A digit for a digit of the same advance: only the first page changes. */
    CHECK(stopping_edit(t, 1, "Paragraph 1 ", "Paragraph 7 ", whole));
    CHECK(stopped_at(whole, &was, &stop, &changed) && changed == 0 && stop == pages);
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 4) == 4 && !stops[0]);
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    /* Lines added: every later page moves and is pending. */
    CHECK(stopping_edit(t, 1, "Paragraph 7 ",
                        "Paragraph 7, with added words that make it longer by more than two "
                        "whole lines of its page, so that every later line moves down, ",
                        whole));
    CHECK(stopped_at(whole, &was, &stop, &changed) && changed == 0 && stop < pages);
    const size_t pending = pages - stop;
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    /* A digit typed while they are pending: nothing past the stop is taken from a pending page. */
    CHECK(stopping_edit(t, 1, "Paragraph 2 ", "Paragraph 8 ", whole));
    CHECK(stopped_at(whole, &was, &stop, &changed) && pages - stop == pending);
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 4) == 4 && stops[0] == pending);
    litryn_vector_destroy(&was);
    litryn_vector_destroy(&whole[1]);
    was = whole[0];
    /* Completed, it keeps the packet units of the pages exact in the stopped capture and equals a
     * cold open. */
    t[1].native.demand.some = false;
    CHECK(litryn_editor_session_prepare(t[1].s, &t[1].report) == LITRYN_OK &&
          t[1].report.phase == LITRYN_LIVE_READY && t[1].report.status == LITRYN_OK);
    CHECK(reuse_tuple(t[1].s, "pendingPages", stops, 4) == 4 && !stops[0]);
    CHECK(t[1].report.kept_units);
    CHECK(equals_cold(t[1].s, &t[1].report));
    litryn_vector_destroy(&was);
    session_close(&t[0]);
    session_close(&t[1]);
    puts("PASS pages taken whole past the stop stay exact; pending ones complete");
    return true;
}
#endif
