#ifndef LITRYN_SEVERAL_PLACES_CHECKS_H
#define LITRYN_SEVERAL_PLACES_CHECKS_H
/* Included by test_publication_locality.c after its session fixtures (session, open_three,
 * close_three, edit_all, edits_all, reuse_tuple, equals_cold, offset_of, position_of,
 * bytes_contain, snapshot_whole), which it reads: edits at several places of one story, in one
 * command or in several before a publication. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* Edits at several places between two publications, each its own transaction: the change holds
 * their splices apart, in order, a splice inside items an earlier one made joined with it. Every
 * session agrees with cold and the verifying one with the full computation, and the driver takes
 * the change whole: letters, splits and notes in several paragraphs, more places than the edit
 * map holds runs, and a letter in a paragraph a split made. */
static bool edits_between_publications_agree(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words.\n\n",
                              p, p % 3 == 1 ? "\\footnote{A note on it.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));

    static const struct
    {
        const char *from[5], *to[5], *name;
        size_t edits;
    } cases[] = {
        {{"Paragraph 8 has", "Paragraph 8z has"},
         {"Paragraph 8z has", "Paragraph 8zy has"},
         "a letter after a letter in one paragraph",
         2},
        {{"Paragraph 3 has", "Paragraph 17 has"},
         {"Paragraph 3z has", "Paragraph 17z has"},
         "letters in two paragraphs apart",
         2},
        {{"Paragraph 5 has", "Paragraph 11 has", "Paragraph 20 has"},
         {"Paragraph 5z has", "Paragraph 11z has", "Paragraph 20z has"},
         "letters in three paragraphs apart",
         3},
        {{"A note on", "Paragraph 21 has"},
         {"A notez on", "Paragraph 21z has"},
         "a letter in a note and one in a later paragraph",
         2},
        {{"Paragraph 6 has enough", "Paragraph 14 has enough"},
         {"Paragraph 6 has\n\nenough", "Paragraph 14 has\n\nenough"},
         "paragraphs split in two places apart",
         2},
        {{"more words.\n\nParagraph 9 has", "more words.\n\nParagraph 15 has"},
         {"more words. Paragraph 9 has", "more words. Paragraph 15 has"},
         "paragraphs joined in two places apart",
         2},
        {{"Paragraph 2 has", "Paragraph 18 has enough"},
         {"Paragraph 2z has", "Paragraph 18 has\n\nenough"},
         "a letter and a paragraph split apart",
         2},
        {{"Paragraph 12 has enough", "Paragraph 12 has\n\nenough"},
         {"Paragraph 12 has\n\nenough", "Paragraph 12 has\n\nenoughz"},
         "a paragraph split and a letter in what it made",
         2},
        {{"Paragraph 7 has enough", "Paragraph 16 has enough"},
         {"Paragraph 7 has\n\nenough", "Paragraph 16 has\n\nenough"},
         "paragraphs with notes split apart",
         2},
        {{"Paragraph 0 has", "Paragraph 10 has", "Paragraph 13 has", "Paragraph 19 has",
          "Paragraph 23 has"},
         {"Paragraph 0z has", "Paragraph 10z has", "Paragraph 13z has", "Paragraph 19z has",
          "Paragraph 23z has"},
         "letters in five paragraphs apart",
         5},
    };

    for (size_t e = 0; e < sizeof(cases) / sizeof(*cases); ++e)
    {
        CHECK(edits_all(t, 3, cases[e].from, cases[e].to, cases[e].edits, cases[e].name));
        for (size_t i = 0; i < 2; ++i)
        {
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
        }
    }
    CHECK(close_three(t));
    puts("PASS edits at several places between publications agree with cold, the driver taking "
         "letters, splits, joins and notes in several paragraphs together");
    return true;
}

/* One command of `count` changes, the same in each of three sessions, then one publication: every
 * one equal to cold and the reusing one's sections equal to verify's; *driven, whether the driver
 * took the realization in both reusing sessions. */
static bool command_agrees(session *t, const litryn_editor_source_change *changes, size_t count,
                           bool *driven)
{
    *driven = true;
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_editor_command command = {.sequence = ++t[i].sequence,
                                         .revision = t[i].report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = changes,
                                         .count = count};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(equals_cold(t[i].s, &t[i].report));
        if (i < 2)
        {
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
            *driven &= taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1;
        }
    }
    CHECK(whole[0].length == whole[1].length &&
          !memcmp(whole[0].data, whole[1].data, whole[0].length));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    return true;
}

/* As command_agrees, the driver taking the realization. */
static bool command_taken(session *t, const litryn_editor_source_change *changes, size_t count,
                          const char *name)
{
    bool driven = false;
    CHECK(command_agrees(t, changes, count, &driven));
    if (!driven)
    {
        fprintf(stderr, "%s: realization not taken\n", name);
    }
    CHECK(driven);
    return true;
}

/* A command of changes in several paragraphs of one story (Replace All, a caret in each of two
 * paragraphs, a style set over a selection across paragraphs) states a splice of the text per run
 * of paragraphs it changes: the driver takes the realization, every session agrees with cold and
 * the verifying one with the full computation. */
static bool commands_in_several_paragraphs_agree(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words.\n\n",
                              p, p % 3 == 1 ? "\\footnote{A note on it.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    session t[3];
    CHECK(open_three(t, text, n, true));

    /* Replace All: "enough" in every paragraph. */
    litryn_editor_source_change all[24];
    for (size_t p = 0; p < 24; ++p)
    {
        char before[32];
        const int k = snprintf(before, sizeof(before), "Paragraph %zu has ", p);
        CHECK(k > 0 && (size_t)k < sizeof(before));
        const size_t at = offset_of(t[0].s, before) + (size_t)k;
        all[p] = (litryn_editor_source_change){at, at + 6, "plenty", 6};
    }
    CHECK(command_taken(t, all, 24, "Replace All in every paragraph"));

    /* A caret in each of two paragraphs, a letter at each; then Enter at each. */
    {
        const size_t a = offset_of(t[0].s, "Paragraph 3 has") + 11;
        const size_t b = offset_of(t[0].s, "Paragraph 17 has") + 12;
        const litryn_editor_source_change letters[2] = {{a, a, "z", 1}, {b, b, "z", 1}};
        CHECK(command_taken(t, letters, 2, "a letter at two carets"));
        const size_t c = offset_of(t[0].s, "Paragraph 5 has plenty") + 15;
        const size_t d = offset_of(t[0].s, "Paragraph 20 has plenty") + 16;
        const litryn_editor_source_change breaks[2] = {{c, c + 1, "\n\n", 2},
                                                       {d, d + 1, "\n\n", 2}};
        CHECK(command_taken(t, breaks, 2, "Enter at two carets"));
    }

    /* A style set over a selection from paragraph 8 into paragraph 10. */
    const size_t start = position_of(t[0].s, "words to wrap across several lines of the page, and "
                                             "then some more words.\n\nParagraph 9");
    const size_t end = position_of(t[0].s, "Paragraph 10 has") + 12;
    CHECK(start != SIZE_MAX && end != SIZE_MAX);
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_editor_command command = {
            .revision = t[i].report.revision, .from = start, .to = end};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_reveal(t[i].s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.has_selection);
        command.sequence = ++t[i].sequence;
        command.kind = LITRYN_EDITOR_SET_FORMAT;
        command.wrapper = LITRYN_AUTHORED_WRAPPER_EMPHASIS;
        command.wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
        CHECK(litryn_editor_session_execute(t[i].s, &command, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
            fprintf(stderr, "a style over paragraphs: status %d\n", receipt.status);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_contain(t[i].s, "\\emph{words to wrap") &&
              bytes_contain(t[i].s, "\\emph{Paragraph 10}"));
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(equals_cold(t[i].s, &t[i].report));
        if (i < 2)
        {
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK);
            CHECK(snapshot_whole(&snap, &whole[i]));
            size_t taken[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
            CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION] == 1);
        }
    }
    CHECK(whole[0].length == whole[1].length &&
          !memcmp(whole[0].data, whole[1].data, whole[0].length));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    CHECK(close_three(t));

    /* Replace All in each of 150 paragraphs: as many splices, taken as one. */
    n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){");
    for (int p = 0; p < 150 && n < sizeof(text); ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap.\n\n", p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(n < sizeof(text));
    CHECK(open_three(t, text, n, true));
    static litryn_editor_source_change many[150];
    for (size_t p = 0; p < 150; ++p)
    {
        char before[32];
        const int k = snprintf(before, sizeof(before), "Paragraph %zu has ", p);
        CHECK(k > 0 && (size_t)k < sizeof(before));
        const size_t at = offset_of(t[0].s, before) + (size_t)k;
        many[p] = (litryn_editor_source_change){at, at + 6, "plenty", 6};
    }
    CHECK(command_taken(t, many, 150, "Replace All in 150 paragraphs"));
    CHECK(close_three(t));

    /* Changes in paragraphs apart, kept paragraphs between them, in a text holding notes and a
     * numbered heading: the semantic lists, the placements, the layout inputs and the editing
     * targets take each run alone, equal to cold and to the full computation, and so does an
     * Enter at three carets apart, which numbers every later paragraph anew. */
    n = (size_t)snprintf(text, sizeof(text),
                         "\\style(for: \\heading, numbering: \"1\")\n\\paginate(s){");
    for (int p = 0; p < 60 && n < sizeof(text); ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%sParagraph %d has enough words%s.\n\n",
                              p % 20 == 10 ? "\\heading(level: 1){Part}\n\n" : "", p,
                              p % 3 == 1 ? "\\footnote{A note on it.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(n < sizeof(text));
    CHECK(open_three(t, text, n, true));
    litryn_editor_source_change apart[12];
    for (size_t p = 0; p < 12; ++p)
    {
        char before[32];
        const int k = snprintf(before, sizeof(before), "Paragraph %zu has ", 5 * p + 2);
        CHECK(k > 0 && (size_t)k < sizeof(before));
        const size_t at = offset_of(t[0].s, before) + (size_t)k;
        apart[p] = (litryn_editor_source_change){at, at + 6, "plenty", 6};
    }
    CHECK(command_taken(t, apart, 12, "Replace All in paragraphs apart"));
    for (size_t i = 0; i < 2; ++i)
    {
        size_t taken[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", taken, 19) == 19);
        CHECK(taken[13 + LITRYN_PARAGRAPH_STAGE_SEMANTICS] == 1);
    }
    litryn_editor_source_change enters[3];
    for (size_t p = 0; p < 3; ++p)
    {
        char before[32];
        const int k = snprintf(before, sizeof(before), "Paragraph %zu has ", 17 * p + 3);
        CHECK(k > 0 && (size_t)k < sizeof(before));
        const size_t at = offset_of(t[0].s, before) + (size_t)k;
        enters[p] = (litryn_editor_source_change){at - 1, at, "\n\n", 2};
    }
    CHECK(command_taken(t, enters, 3, "Enter at three carets apart"));
    CHECK(close_three(t));
    puts("PASS a command of changes in several paragraphs (Replace All, two carets, a style over "
         "paragraphs) states a splice per run of them, taken and equal to cold");
    return true;
}

/* An edit equal to cold in each of three sessions (edit_all) whose layout the composer took from
 * the last one's plans (LITRYN_PARAGRAPH_SPLICE_TAKEN) in the reusing and the verifying session. */
static bool edit_placed(session *t, const char *from, const char *to, const char *name)
{
    CHECK(edit_all(t, 3, from, to, name));
    for (size_t i = 0; i < 2; ++i)
    {
        size_t counts[19] = {0};
        CHECK(reuse_tuple(t[i].s, "paragraphEdits", counts, 19) == 19);
        if (counts[8 + LITRYN_PARAGRAPH_SPLICE_TAKEN] != 1)
            fprintf(stderr, "%s: composer splices %zu %zu %zu %zu %zu in session %zu\n", name,
                    counts[8], counts[9], counts[10], counts[11], counts[12], i);
        CHECK(counts[8 + LITRYN_PARAGRAPH_SPLICE_TAKEN] == 1);
    }
    return true;
}

/* An edit whose text changes at places far apart: whether its text is set whole (a shared value is
 * among its settings, and a note's body in other lines is set with all the text), and in how many
 * of its columns the page flow may look for the lines that stand there in the reusing session. */
typedef struct places_edit
{
    const char *from, *to, *name;
    size_t columns;
    bool whole;
} places_edit;

/* Each edit in turn on three sessions of `text`: every one equal to cold, the verifying one's
 * stages to the full computation, and the composition and the flow taking what stands between the
 * places as it was. */
static bool places_taken(const char *text, size_t n, const places_edit *edits, size_t count)
{
    session t[3];
    litryn_stage_work work = {0};
    CHECK(open_three(t, text, n, true));
    t[0].native.work = &work;
    for (size_t e = 0; e < count; ++e)
    {
        work = (litryn_stage_work){0};
        CHECK(edits[e].whole ? edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name)
                             : edit_placed(t, edits[e].from, edits[e].to, edits[e].name));
        const size_t sought = work.stage[LITRYN_STAGE_PAGINATION].made;
        if (sought > edits[e].columns)
            fprintf(stderr, "%s: the lines of %zu columns looked for\n", edits[e].name, sought);
        CHECK(sought <= edits[e].columns);
    }
    CHECK(close_three(t));
    return true;
}

/* Paragraphs changed by one edit in several places of a long text: a heading and its entry in the
 * contents before the text, both a line longer or not; a shared value shown in three paragraphs;
 * headings numbered anew after one is put in; a letter in the first footnote alone, its body plain
 * or opening with a list; words in a note that push the notes after them on while the text stands;
 * and paragraphs with footnotes or endnotes joined. The composer and the flow take the text, the
 * notes and the note areas between the places as they stood. */
static bool places_apart_are_placed_alone(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\let(edition: \"third edition\")\n"
                                "\\style(for: \\heading, numbering: \"1\")\n"
                                "\\paginate(s){\\contents(page-numbers: false)\n\n");
    for (int p = 0; p < 90; ++p)
    {
        if (p % 15 == 5)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "\\heading(level: 1){Part %d of the text}\n\n", p / 15);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s%s, and then some more words.\n\n",
                              p, p % 30 == 12 ? " in the \\edition" : "",
                              p % 9 == 4 ? "\\footnote{Note on what paragraph says.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "End.}\n");
    CHECK(n < sizeof(text));

    static const places_edit listed[] = {
        {"Part 3 of", "Part 3z of", "a letter in a heading the contents lists", 1, false},
        {"Part 3z of the text",
         "Part 3z of the text, whose heading is now so long that it takes a line more than it did, "
         "both where it stands and in the contents",
         "a heading a line longer in both places", 6, false},
        {"third edition", "fourth and last edition", "a shared value shown in three places", 6,
         true},
        {"fourth and last edition", "fourth", "the shared value short", 6, true},
        {"Paragraph 40 has", "\\heading(level: 1){Another part}\n\nParagraph 40 has",
         "a heading put in before numbered ones", 5, false},
        {"Paragraph 13 has enough", "Paragraph 13 has\n\nenough", "a footnoted paragraph split", 1,
         false},
        {"more words.\n\nParagraph 23 ", "more words. Paragraph 23 ",
         "paragraphs with footnotes joined", 1, false},
    };

    CHECK(places_taken(text, n, listed, sizeof(listed) / sizeof(*listed)));

    /* Notes: the first one alone, plain or opening with a list, and one that pushes later ones. */
    for (int k = 0; k < 2; ++k)
    {
        n = (size_t)snprintf(text, sizeof(text),
                             "\\paginate(s, width: 4in, height: 5in, margin: 0.5in){\n\n");
        for (int p = 0; p < 60; ++p)
        {
            n += (size_t)snprintf(
                text + n, sizeof(text) - n,
                "Paragraph %d has enough words to wrap across several lines%s, and then some more "
                "words.\n\n",
                p,
                p == 3 ? k ? "\\footnote{\\list{\\item{First point}\\item{Second point}}After the "
                             "points, a last line.}"
                           : "\\footnote{The first note stands on its own line.}"
                : p % 4 == 3
                    ? "\\footnote{A note whose words fill more than one line of the page, so that "
                      "it may be split where its page is full; and then some more of them.}"
                    : "");
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "End.\n\n}\n");
        CHECK(n < sizeof(text));

        const places_edit noted[] = {
            {k ? "First point" : "first note", k ? "First points" : "first notes",
             "a letter in the first footnote", 1, false},
            {k ? "Second point" : "own line", k ? "Second" : "own lin",
             "letters taken from the first footnote", 1, false},
            {"Paragraph 35 has enough words to wrap across several lines\\footnote{A note whose",
             "Paragraph 35 has enough words to wrap across several lines\\footnote{A note with "
             "many more words than it had, as many as take another line or two of the page and "
             "leave less room there, whose",
             "a note that pushes on", 15, true},
            {"many more words than it had, as many as take another line or two of the page and "
             "leave less room there, whose",
             "words", "the note short", 15, true},
        };

        CHECK(places_taken(text, n, noted, sizeof(noted) / sizeof(*noted)));
    }

    /* Endnotes: the text and their bodies, each changed. */
    n = (size_t)snprintf(text, sizeof(text), "\\paginate(s){\n\n");
    for (int p = 0; p < 90; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page%s, and then some more words.\n\n",
                              p, p % 3 == 1 ? "\\endnote{What was said of it.}" : "");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "\\endnotes\n\n}\n");
    CHECK(n < sizeof(text));

    static const places_edit ended[] = {
        {"more words.\n\nParagraph 11 ", "more words. Paragraph 11 ",
         "paragraphs with an endnote joined", 1, false},
        {"What was said", "What was then said", "a word in the first endnote", 1, false},
    };

    CHECK(places_taken(text, n, ended, sizeof(ended) / sizeof(*ended)));
    puts("PASS an edit that changes a text at places apart (a heading and its contents entry, a "
         "shared value, renumbered headings, notes, joined paragraphs with notes) places those "
         "alone and equals cold");
    return true;
}

#endif
