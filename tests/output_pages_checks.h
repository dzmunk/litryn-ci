#ifndef LITRYN_OUTPUT_PAGES_CHECKS_H
#define LITRYN_OUTPUT_PAGES_CHECKS_H
/* Included by test_publication_locality.c after its session fixtures, which it reads: output made
 * while pages are pending. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* One output of a session's shown publication, numbered as in an_output_composes_its_pages. */
static litryn_result output_made(session *t, size_t kind, size_t last, litryn_vector *out)
{
    const litryn_u64 revision = t->report.revision;
    const litryn_u64 publication = t->report.publication;
    const size_t pages[4] = {SIZE_MAX, 0, last / 2, last};
    return kind < 4 ? litryn_editor_session_proof(t->s, revision, publication, !kind, pages[kind],
                                                  SIZE_MAX, false, out)
           : kind == 4
               ? litryn_editor_session_proof_pdfx(t->s, revision, publication, 0, SIZE_MAX, false,
                                                  out)
               : litryn_editor_session_proof_reflowable(t->s, revision, publication, kind == 6, 0,
                                                        "Title", SIZE_MAX, false, out);
}

static bool bytes_hold(const litryn_vector *v, const char *text, size_t length)
{
    const unsigned char *bytes = v->data;
    bool holds = false;
    for (size_t at = 0; !holds && at + length <= v->length; ++at)
    {
        holds = !memcmp(bytes + at, text, length);
    }
    return holds;
}

/* A publication of which two pages are exact writes the same PDF, SVG pages, refusal of PDF/X-4,
 * HTML and EPUB as one exact on every page: links from the first page to the last, a contents'
 * page numbers, notes, a header's copies, figures read at their lines, and a picture's file, a face
 * and characters of another only a far page shows. Nothing of it stays: the session holds what it
 * did, shows the pages it did, and its next edit is a whole session's. */
static bool an_output_composes_its_pages(void)
{
    static const char *const names[] = {"PDF",     "first SVG", "middle SVG", "last SVG",
                                        "PDF/X-4", "HTML",      "EPUB"};
    static unsigned char picture[4096];
    size_t picture_length = 0;
    CHECK(read_file("examples/resources/fade.png", picture, sizeof(picture), &picture_length));
    size_t n =
        (size_t)snprintf(source, CAP,
                         "\\document(language: en, header: {Page \\page-number of \\page-count})\n"
                         "\\style(basic, font-family: \"Tinos\")\n"
                         "\\paginate(body){\\contents(page-numbers: true)\n\nSee page \\ref(far, "
                         "show: page) and \\ref(shown).\n\n");
    for (size_t p = 0; p < 480; ++p)
    {
        n += (size_t)snprintf(
            source + n, CAP - n, "%s",
            p == 330      ? "\\heading(far, level: 1){A chapter far on}\n\n"
            : p == 210    ? "\\figure(shown){\\rectangle(width: 20mm, height: 10mm, fill: "
                            "red)\n\\caption{A box.}}\n\n"
            : p == 470    ? "\\figure(numbering: none){\\image(\"images/art.png\", width: "
                            "1in, alt: \"A fade\")}\n\n\\emph{\xc3\x86gir \xc3\x98}\n\n"
            : p % 20 == 0 ? "\\heading(level: 1){A chapter}\n\n"
                          : "");
        n += (size_t)snprintf(
            source + n, CAP - n,
            "Paragraph %zu of the body has \\strong{enough} words to wrap across "
            "several lines%s of its page, a \\rectangle(width: 4pt, height: 4pt, "
            "fill: black) and a few more words, and then a second sentence which is "
            "there to fill the paragraph's lines, so that the pages come sooner "
            "than they would from short ones.\n\n",
            p, p % 7 == 3 ? "\\footnote{A note on it.}" : "");
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it, after \\ref(far, show: title).}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 2));
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_editor_session_library_supply(t[i].s, "images/art.png", picture,
                                                   picture_length) == LITRYN_OK);
    }
    for (size_t round = 0; round < 2; ++round)
    {
        litryn_vector whole[2] = {0};
        CHECK(stopping_edit(t, 2, round ? "Paragraph 0 Z of" : "Paragraph 0 of",
                            round ? "Paragraph 0 of" : "Paragraph 0 Z of", whole));
        const size_t pages = sections_pages(&whole[1]);
        unsigned char states[512];
        /* More than a PDF takes at a time. */
        CHECK(pages > 32 && pages <= sizeof(states) && sections_pages(&whole[0]) == pages &&
              page_states(&whole[1], pages, states));
        size_t pending = 0;
        for (size_t p = 0; p < pages; ++p)
        {
            pending += !(states[p] & 1);
        }
        CHECK(pending > pages / 2);
        litryn_vector_destroy(&whole[0]);
        litryn_vector_destroy(&whole[1]);
        for (size_t kind = 0; kind < sizeof(names) / sizeof(names[0]); ++kind)
        {
            const size_t held = t[1].memory.live_bytes;
            litryn_vector made[2] = {0};
            for (size_t i = 0; i < 2; ++i)
            {
                const litryn_result r = output_made(&t[i], kind, pages - 1, &made[i]);
                if (r != LITRYN_OK)
                    fprintf(stderr, "%s, %s session: %d\n", names[kind], i ? "pending" : "whole",
                            r);
                CHECK(r == LITRYN_OK && made[i].length > 16);
            }
            if (kind > 4)
            {
                CHECK(bytes_hold(&made[0], "images/", 7) && bytes_hold(&made[0], "fonts/", 6) &&
                      bytes_hold(&made[0], "font-weight: 400;\n  font-style: italic;\n}", 41));
            }
            if (made[0].length != made[1].length ||
                memcmp(made[0].data, made[1].data, made[0].length))
            {
                const unsigned char *a = made[0].data, *b = made[1].data;
                size_t at = 0;
                while (at < made[0].length && at < made[1].length && a[at] == b[at])
                {
                    ++at;
                }
                fprintf(stderr, "%s: %zu and %zu bytes, apart from %zu\n", names[kind],
                        made[0].length, made[1].length, at);
                CHECK(false);
            }
            litryn_vector_destroy(&made[0]);
            litryn_vector_destroy(&made[1]);
            if (kind) /* The first output keeps what it read of each picture's file. */
            {
                CHECK(t[1].memory.live_bytes == held);
            }
        }
    }
    CHECK(close_sessions(t, 2));
    puts("PASS an output composes the pages it takes: the same bytes as from every page, and "
         "nothing kept");
    return true;
}

/* Each page shows its chapter's title in a frame with room for one line, and only the last
 * chapter's title needs more. With its pages pending, the check of every page and the PDF tell of
 * it as they do where every page is exact: the same texts without room, and no output. */
static bool an_output_checks_pending_pages(void)
{
    size_t n =
        (size_t)snprintf(source, CAP,
                         "\\document(language: en)\n"
                         "\\artwork(folio){\\frame(x: 1in, y: 0.3in, width: 2in, height: 0.25in)"
                         "{\\ref(\\heading(level: 1), show: title)}}\n"
                         "\\paginate(body, decorations: folio){\\heading(level: 1){A chapter}\n\n");
    for (size_t p = 0; p < 160; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%s",
                              p == 140
                                  ? "\\heading(level: 1){A last chapter with a title which is far "
                                    "too long for the one line of the frame it is shown in}\n\n"
                                  : "");
        n += (size_t)snprintf(
            source + n, CAP - n,
            "Paragraph %zu of the body has enough words to wrap across several lines of its page, "
            "and then a second sentence which is there to fill the paragraph's lines, so that the "
            "pages come sooner than they would from short ones.\n\n",
            p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    session t[2];
    CHECK(open_stopping(t, source, n, 2));
    litryn_vector whole[2] = {0};
    CHECK(stopping_edit(t, 2, "Paragraph 0 of", "Paragraph 0 Z of", whole));
    const size_t pages = sections_pages(&whole[1]);
    unsigned char states[512];
    CHECK(pages > 4 && pages <= sizeof(states) && page_states(&whole[1], pages, states) &&
          !(states[pages - 1] & 1));
    size_t blocked[2];
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&whole[i]);
        litryn_native_preflight found = {0};
        CHECK(litryn_editor_session_preflight(t[i].s, t[i].report.revision, t[i].report.publication,
                                              &found) == LITRYN_OK);
        CHECK(found.pages == pages && found.stories > pages &&
              found.flags[found.stories - 1] == LITRYN_NATIVE_PROOF_OVERSET);
        blocked[i] = found.blocked;
        litryn_native_preflight_release(&found);
        litryn_vector made = {0};
        CHECK(output_made(&t[i], 0, pages - 1, &made) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !made.length);
    }
    CHECK(blocked[0] && blocked[0] < pages / 2 && blocked[1] == blocked[0]);
    CHECK(close_sessions(t, 2));
    puts("PASS an output's check reads the pages still pending: a text without room there is told "
         "and refuses the PDF");
    return true;
}
#endif
