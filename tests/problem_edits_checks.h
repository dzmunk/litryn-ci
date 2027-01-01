#ifndef LITRYN_PROBLEM_EDITS_CHECKS_H
#define LITRYN_PROBLEM_EDITS_CHECKS_H
/* Included by test_publication_locality.c after open_scopes_checks.h (scope_edit, scope_edits,
 * scope_text, scope_append), which it reads: edits of a text that holds problems, each standing in
 * as its bytes (LANGUAGE "Problems and their stand-ins"). One edited elsewhere is taken with its
 * paragraph, and one met by a walk stands in there, a value in error found by the walk among them:
 * no edit makes the text whole again. Each is the same in three sessions, equal to cold and to each
 * other, one of them comparing every stage with the full computation. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* `count` paragraphs or objects with a problem, each after four plain paragraphs. */
static size_t problems_text(char *text, size_t cap, const char *const *each, size_t count)
{
    size_t n = scope_append(text, cap, 0, "\\paginate(s){");
    for (size_t k = 0; k < count; ++k)
    {
        char word[40];
        snprintf(word, sizeof(word), "Part %zu paragraph", k);
        n = scope_text(text, cap, n, "", word, 4, "\n\n");
        n = scope_append(text, cap, n, each[k]);
    }
    return scope_append(text, cap, n, "End.}\n");
}

/* Values in error, names of nothing and files that are not there. */
static bool values_in_error_go_on(void)
{
    static char text[64 * 1024];
    static const char *const each[] = {
        "A \\color(nocolour){word} here.\n\n",
        "See \\ref(nothing) there.\n\n",
        "A \\strong(weight: heavy){first} and a \\color(nocolour){second} one.\n\n",
        "A picture \\image(\"nothing.png\", width: 1in) here.\n\n",
        "\\list{\\item{First item.}\n\\item{A \\color(nocolour){word} in one.}\n\\item{Last "
        "item.}}\n\n",
        "With a note\\footnote{On \\color(nocolour){colour}.} here.\n\n",
        "\\block(space-before: 3zz){Words in a block.}\n\n",
        "\\table{\\row{Cell | A \\color(nocolour){word}}\n\\row{Other | Cells}}\n\n",
        "A note's\\footnote{On it.\n\n\\rectangle(width: 1in, height: 1in, anchor: top)\n\nEnd.} "
        "shape.\n\n"};
    const size_t n = problems_text(text, sizeof(text), each, sizeof(each) / sizeof(*each));
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"Part 1 paragraph 1 has"}, {"Part 1 paragraph 1z has"}, 1, "a letter in plain words"},
        {{"Part 5 paragraph 2 has enough"},
         {"Part 5 paragraph 2 has\n\nenough"},
         2,
         "a split in plain words"},
        {{"Part 5 paragraph 2 has\n\nenough"},
         {"Part 5 paragraph 2 has enough"},
         1,
         "a join in plain words"},
        {{"A \\color"}, {"Az \\color"}, 1, "a letter beside a value in error"},
        {{"\\color(nocolour){word}"}, {"\\color(nocolour){wordz}"}, 1, "a letter in its call"},
        {{"\\color(nocolour){wordz}"}, {"\\color(black){wordz}"}, 1, "it made right"},
        {{"\\color(black){wordz}"}, {"\\color(blackz){wordz}"}, 1, "it put in error again"},
        {{"{second} one"}, {"{second} onez"}, 1, "a letter beside two values in error"},
        {{"\\strong(weight: heavy){first}"}, {"{first}"}, 1, "one of them made braces alone"},
        {{"A {first}"}, {"A {firstz}"}, 1, "a letter in braces alone"},
        {{"A {firstz}"}, {"A \\strong{first}"}, 1, "a command before them"},
        {{"\\ref(nothing) there"}, {"\\ref(nothing) therez"}, 1, "a letter beside a reference"},
        {{"A picture"}, {"A picturez"}, 1, "a letter beside a missing picture"},
        {{"First item"}, {"First itemz"}, 4, "a letter in an item before one"},
        {{"{word} in one"}, {"{word} in onez"}, 2, "a letter in an item with one"},
        {{"\n\\item{Last"}, {"\nstray \\item{Last"}, 2, "a word between two items"},
        {{"stray \\item"}, {"strayz \\item"}, 1, "a letter in it"},
        {{"First itemz"}, {"First item"}, 1, "a letter in a list with one"},
        {{"\nstrayz \\item{Last"}, {"\n\\item{Last"}, 7, "it taken away"},
        {{"Part 6 paragraph 0 has"},
         {"Part 6 \\color(nocolour){paragraph} 0 has"},
         1,
         "one more before others"},
        {{"Part 6 \\color(nocolour){paragraph} 0 has"},
         {"Part 6 paragraph 0 has"},
         1,
         "it taken away"},
        {{"On \\color"}, {"Onz \\color"}, 3, "a letter in a note with one"},
        {{"With a note"}, {"Withz a note"}, 1, "a letter in the paragraph of that note"},
        {{"Words in"}, {"Wordsz in"}, 1, "a letter in a block that is one"},
        {{"space-before: 3zz"}, {"space-before: 3pt"}, 1, "the block made right"},
        {{"space-before: 3pt"}, {"space-before: 3zz"}, 1, "the block put in error again"},
        {{"Cell | A"}, {"Cellz | A"}, 4, "a letter in a table with one"},
        {{"On it."}, {"Onz it."}, 6, "a letter in a note with an object at its column's top"},
        {{"Part 0 paragraph 0 has"},
         {"\\color(nocolour){Part} 0 paragraph 0 has"},
         1,
         "one first in the text"},
        {{"Part 2 paragraph 1 has", "Part 8 paragraph 1 has"},
         {"Part 2 \\color(nocolour){paragraph} 1 has", "Part 8 \\ref(nowhere) paragraph 1 has"},
         2,
         "two in one edit"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS an edit of a text with values in error makes the chunks beside it again, one that "
         "a walk meets standing in there");
    return true;
}

/* A text that reads the pages it is set on is composed twice, its pages found by the first: an edit
 * makes what it makes again in each. */
static bool problems_go_on_beside_page_numbers(void)
{
    static char text[64 * 1024];
    static const char *const each[] = {"\\heading{A heading}\n\nOn page \\page-number there.\n\n",
                                       "A \\color(nocolour){word} here.\n\n",
                                       "An \\nosuch{call} here.\n\n",
                                       "\\contents\n\n",
                                       "",
                                       "",
                                       "",
                                       "",
                                       "",
                                       "\\heading{Another}\n\nLast on page \\page-number.\n\n"};
    const size_t n = problems_text(text, sizeof(text), each, sizeof(each) / sizeof(*each));
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"Part 1 paragraph 1 has"}, {"Part 1 paragraph 1z has"}, 2, "a letter in plain words"},
        {{"On page"}, {"\\color(nocolour){On} page"}, 2, "one beside a page's number"},
        {{"\\color(nocolour){On} page"}, {"\\color(nocolour){On} thez page"}, 2, "a letter there"},
        {{"\\color(nocolour){On} thez page"}, {"On page"}, 2, "it taken away"},
        {{"An \\nosuch"}, {"Anz \\nosuch"}, 2, "a letter beside a call to no command"},
        {{"A \\color"}, {"Az \\color"}, 2, "a letter beside a value in error"},
        {{"{A heading}"}, {"{A headingz}"}, 4, "a letter in a heading that is listed"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS an edit of a text with problems that reads its pages makes the chunks beside it "
         "again in each composition");
    return true;
}

/* A problem goes where a declaration elsewhere gives what was missing, and comes with one that is
 * renamed or says otherwise: every text that asks for it is made again. */
static bool problems_follow_declarations(void)
{
    static char text[64 * 1024];
#define GOLD(magenta) "(spot: \"Gold\", fallback: (c: 0%, m: " magenta ", y: 90%, k: 0%))"
    static const char *const each[] = {"A \\color(ink){word} here.\n\n",
                                       "A \\format(font-weight: heavier){word} here.\n\n",
                                       "\\block(style: aside){Words in a block.}\n\n",
                                       "\\block(space-before: \\gap()){Words in another.}\n\n",
                                       "See \\ref(later) there.\n\n",
                                       "\\figure{\\badge\\caption{A picture of it.}}\n\n",
                                       "The \\edition here.\n\n",
                                       "\\table{\\row{\\cell(span: wide){a}}\n\\row{a | b}}\n\n",
                                       "In \\color(" GOLD("20%") "){gold} here.\n\n"};
    const size_t n = problems_text(text, sizeof(text), each, sizeof(each) / sizeof(*each));
    CHECK(n < sizeof(text));
#define DECLARED(declaration) {"End.}\n"}, {"End.}\n" declaration "\n"}
    static const scope_edit edits[] = {
        {DECLARED("\\let(ink: black)"), 0, "a colour declared"},
        {DECLARED("\\let(heavier: 700)"), 0, "a weight declared"},
        {DECLARED("\\style(aside, space-before: 6pt)"), 0, "a style declared"},
        {DECLARED("\\command(gap, value: 4pt)"), 0, "a value command declared"},
        {DECLARED("\\paginate(z){\\heading(later){Found}}"), 0, "a heading of that name written"},
        {DECLARED("\\artwork(badge){\\rectangle(x: 0in, y: 0in, width: 0.2in, height: 0.1in)}"), 0,
         "an artwork declared"},
        {DECLARED("\\let(edition: \"Autumn\")"), 0, "a shown value declared"},
        {DECLARED("\\let(wide: 2)"), 0, "a cell's span declared"},
        {{"Part 3 paragraph 1 has"}, {"Part 3 paragraph 1z has"}, 1, "a letter with none left"},
        {DECLARED("\\let(other: " GOLD("30%") ")"), 0, "an ink disputed"},
        {{GOLD("30%")}, {GOLD("20%")}, 0, "it agreed on"},
        {{"\\let(ink:"}, {"\\let(inks:"}, 0, "a colour's name changed"},
        {{"\\let(edition: \"Autumn\")"}, {"\\let(edition: 3)"}, 0, "another value shown"},
        {{"\\let(edition: 3)"}, {"\\let(edition: black)"}, 0, "a value no text shows"},
        {{"\\artwork(badge)"}, {"\\artwork(badges)"}, 0, "an artwork's name changed"},
        {{"\\heading(later)"}, {"\\heading"}, 0, "a heading's name taken away"},
        {{"\\let(wide: 2)"}, {"\\let(wide: 3)"}, 0, "a span that does not fit"},
        {{"\\command(gap, value: 4pt)\n"}, {""}, 0, "a command taken away"},
        {{"Part 3 paragraph 1z has"}, {"Part 3 paragraph 1 has"}, 1, "a letter beside them again"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
#undef DECLARED
#undef GOLD
    puts("PASS a problem goes and comes with the declaration elsewhere that settles or makes it");
    return true;
}

/* Calls to no command. */
static bool unknown_commands_go_on(void)
{
    static char text[64 * 1024];
    static const char *const each[] = {
        "An \\nosuch{call} here.\n\n",
        "\\list{\\item{First item.}\n\\item{An \\nosuch{item}.}\n\\item{Last item.}}\n\n",
        "\\figure{\\nosuch\\caption{A picture of no command.}}\n\n",
        "\\table{\\row{Cell | A \\nosuch cell}\n\\row{Other | Cells}}\n\n",
        "\\nosuch{\\heading{A heading in it.}}\n\n"};
    const size_t n = problems_text(text, sizeof(text), each, sizeof(each) / sizeof(*each));
    CHECK(n < sizeof(text));
    static const scope_edit edits[] = {
        {{"Part 1 paragraph 1 has"}, {"Part 1 paragraph 1z has"}, 1, "a letter in plain words"},
        {{"An \\nosuch"}, {"Anz \\nosuch"}, 1, "a letter beside a call to no command"},
        {{"\\nosuch{call}"}, {"\\nosuch{callz}"}, 1, "a letter in it"},
        {{"\\nosuch{callz}"}, {"\\nosuchz{callz}"}, 1, "a letter in its name"},
        {{"\\nosuchz{callz}"}, {"\\emph{callz}"}, 1, "a command there is in its place"},
        {{"\\emph{callz}"}, {"\\nosuch{callz}"}, 1, "none there again"},
        {{"An \\nosuch{item}"}, {"Anz \\nosuch{item}"}, 2, "a letter in an item with one"},
        {{"Part 2 paragraph 0 has"},
         {"Part 2 \\nosuch{x} paragraph 0 has"},
         1,
         "one more before others"},
        {{"Part 2 \\nosuch{x} paragraph 0 has"}, {"Part 2 paragraph 0 has"}, 1, "it taken away"},
        {{"Cell | A"}, {"Cellz | A"}, 4, "a letter in a table with one"},
        {{"A picture of"}, {"A picturez of"}, 2, "a letter in a figure of one"},
        {{"A heading in"}, {"A headingz in"}, 1, "a letter in a heading in one"},
        {{"Part 0 paragraph 0 has"},
         {"\\nosuch{Part} 0 paragraph 0 has"},
         1,
         "one first in the text"},
        {{"Part 1 paragraph 3 has", "Part 3 paragraph 1 has"},
         {"Part 1 \\color(nocolour){paragraph} 3 has", "Part 3 \\nosuch{x} paragraph 1 has"},
         2,
         "one and a value in error in one edit"},
    };
    CHECK(scope_edits(text, n, edits, sizeof(edits) / sizeof(*edits)));
    puts("PASS an edit of a text with calls to no command makes the chunks beside it again, one "
         "that a walk meets standing in there");
    return true;
}

/* A letter typed right after a file's only paginate makes the two a line of text at the file's
 * root, which no text owner holds: the document has no pages, as its publication says like a cold
 * build's, whatever font its text is in, and taken out again the letter brings them back. */
static bool a_letter_after_the_only_paginate_leaves_no_pages(void)
{
    static const char *const families[] = {"Tinos", "EB Garamond"};
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    for (size_t k = 0; k < 2 * sizeof(families) / sizeof(*families); ++k)
    {
        const int n = snprintf(source, CAP,
                               "\\style(basic, font-family: \"%s\")\n\\document(style: basic)\n"
                               "\\paginate(s){Some words.}",
                               families[k / 2]);
        CHECK(n > 0 && n < CAP);
        const size_t end = (size_t)n;
        session t[3];
        CHECK(open_three(t, source, end, k % 2));
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(session_edit(&t[i], end, end, "x"));
            CHECK(session_edit(&t[i], end, end + 1, ""));
        }
        CHECK(close_three(t));
    }
    session_families_close(faces);
    puts("PASS a letter right after a file's only paginate leaves no pages, and taken out brings "
         "them back, as cold");
    return true;
}

#endif
