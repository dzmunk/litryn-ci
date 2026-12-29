#ifndef LITRYN_REFERENCE_CHECKS_H
#define LITRYN_REFERENCE_CHECKS_H
/* Included by test_publication_locality.c after its sessions and edits. */

/* What a text shows of another place by its name (LANGUAGE "\ref"), of the document's title, of
 * its own page and of the day: an edit elsewhere that gives the name another meaning, gives it one
 * or takes it away makes the paragraphs showing it again, equal to cold, and takes every other one
 * from the last realization and view. */
#define REFERENCE_HEAD "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
#define REFERENCE_NUMBERED REFERENCE_HEAD "\\style(for: \\heading, numbering: \"{n}\")\n"
#define REFERENCE_WORDS "Some words, and enough of them that the line goes on for a while.\n\n"
/* An id given to the first heading that the second already has: the first is what it names. */
#define REFERENCE_TWICE(shown) \
    REFERENCE_NUMBERED "\\paginate(text){\n\n\\heading(id: econd){Alpha}\n\n" REFERENCE_WORDS \
                       "\\heading(id: second){Beta}\n\nMore words " shown " here.\n\n" \
                       "The last words.\n\n}\n"

static bool references_follow_names(void)
{
    static const struct
    {
        const char *name, *text, *from, *to;
        size_t taken; /* 1 where the edit is in the text itself (edit_taken). */
    } cases[] = {
        {"an id given to an earlier heading, its number shown",
         REFERENCE_TWICE("\\ref(second, show: number)"), "econd){Alpha", "second){Alpha", 1},
        {"an id given to an earlier heading, its label shown", REFERENCE_TWICE("\\ref(second)"),
         "econd){Alpha", "second){Alpha", 1},
        {"an id given to an earlier heading, its title shown",
         REFERENCE_TWICE("\\ref(second, show: title)"), "econd){Alpha", "second){Alpha", 1},
        {"an id given to an earlier heading, its page shown",
         REFERENCE_NUMBERED "\\paginate(text, width: 3in, height: 2in, margin: 0.25in){\n\n"
                            "\\heading(id: econd){Alpha}\n\n" REFERENCE_WORDS REFERENCE_WORDS
                                REFERENCE_WORDS REFERENCE_WORDS
                            "\\heading(id: second){Beta}\n\nMore words \\ref(second, show: page) "
                            "here.\n\nThe last words.\n\n}\n",
         "econd){Alpha", "second){Alpha", 1},
        {"the same past a page break",
         REFERENCE_NUMBERED
         "\\paginate(text){\n\n\\heading(id: econd){Alpha}\n\n" REFERENCE_WORDS
         "\\break(page)\n\n\\heading(id: second){Beta}\n\nMore words \\ref(second, show: page) "
         "here.\n\nThe last words.\n\n}\n",
         "econd){Alpha", "second){Alpha", 1},
        {"an id read before anything had it",
         REFERENCE_NUMBERED "\\paginate(text){\n\n\\heading(id: thir){Alpha}\n\n" REFERENCE_WORDS
                            "More words \\ref(third) here.\n\nAnd more \\ref(third, show: page) "
                            "there.\n\nThe last words.\n\n}\n",
         "thir){Alpha", "third){Alpha", 1},
        {"a title typed where a text already shows it",
         REFERENCE_HEAD
         "\\paginate(text){\n\n\\title{}\n\n" REFERENCE_WORDS
         "The name of this is \\ref(\\title) and no other.\n\nThe last words.\n\n}\n",
         "\\title{}", "\\title{Tides}", 1},
        {"a frame's id given",
         REFERENCE_HEAD
         "\\page{\\frame(id: plac, x: 1in, y: 1in, width: 2in, height: 2in){Framed words.}}\n"
         "\\paginate(text){\n\n" REFERENCE_WORDS
         "More words on page \\ref(place, show: page) here.\n\nThe last words.\n\n}\n",
         "id: plac,", "id: place,", 2},
        {"a page added under fields in a text's own words",
         REFERENCE_HEAD
         "\\paginate(text){\n\n" REFERENCE_WORDS
         "This is page \\page-number of \\page-count here.\n\n\\break(page)\n\n"
         "This is page \\page-number of \\page-count there.\n\nThe last words.\n\n}\n",
         "The last words", "\\break(page)\n\nThe last words", 1},
        {"a letter beside the day",
         "\\document(font-family: \"Tinos\", font-size: 12pt, date: \"2026-12-24\")\n"
         "\\paginate(text){\n\n" REFERENCE_WORDS
         "Written \\today and nothing else.\n\nThe last words.\n\n}\n",
         "Some words", "Some xwords", 1},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        session t[3];
        CHECK(open_three(t, cases[i].text, strlen(cases[i].text), true));
        CHECK(edit_taken(t, cases[i].from, cases[i].to, cases[i].name, cases[i].taken, 2));
        CHECK(edit_taken(t, cases[i].to, cases[i].from, cases[i].name, cases[i].taken, 2));
        CHECK(close_three(t));
    }
    puts("PASS a text showing what an id names, the title, its page or the day follows an edit "
         "that gives any of them another meaning, taking its other paragraphs as they were");
    return true;
}

#endif
