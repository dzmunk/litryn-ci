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

/* An id given to an element whose text stands, an item of several paragraphs, an equation and a
 * footnote of several, is where references to it lead at once, one written before it as well; one
 * taken away leads nowhere. Three sessions (open_three) agree with each other and with cold. */
static bool ids_are_given_to_text_that_stands(void)
{
    static char text[64 * 1024];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\document(math-font: \"STIX Two Math\")\n"
                                "\\paginate(s, width: 4in, height: 4in, margin: 0.5in){Early.\n\n");
    for (int p = 0; p < 48; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "%sParagraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words%s.\n\n",
                              p == 12   ? "\\list{\\item{"
                              : p == 24 ? "\\equation(numbering: \"({n})\"){x^2 = y}\n\n"
                                        : "",
                              p,
                              p == 23   ? ".}\\item{And one more"
                              : p == 36 ? "\\footnote{First of the note.\n\nSecond.\n\nThird.}"
                                        : "");
        if (p == 23)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "}}\n\n");
        }
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "Late.}\n");
    litryn_live_native_policy saved;
    CHECK(give_maths_face(&saved));
    session t[3];
    CHECK(open_three(t, text, n, true));

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {
        {"\\item{Paragraph 12 has", "\\item(far){Paragraph 12 has", "an id given to an item"},
        {"Late.", "Late, \\ref(far, show: page).", "a reference after it"},
        {"Early.", "Early, \\ref(far, show: page).", "a reference before it"},
        {"\\equation(numbering", "\\equation(sum, numbering", "an id given to an equation"},
        {"Early, ", "Early, \\ref(sum), \\ref(sum, show: page), ", "references to the equation"},
        {"\\footnote{First", "\\footnote(note){First", "an id given to a note"},
        {"Early, ", "Early, \\ref(note), \\ref(note, show: page), ", "references to the note"},
        {"Paragraph 5 has", "Paragraph 5 now has", "a word before them all"},
        {"Paragraph 14 has", "Paragraph 14 now has", "a word in the item"},
        {"Second.", "Second one.", "a word in the note"},
        {"\\item(far){Paragraph 12", "\\item(near){Paragraph 12", "another id for the item"},
        {"\\item(near){Paragraph 12", "\\item(far){Paragraph 12", "its id again"},
        {"\\item(far){Paragraph 12", "\\item{Paragraph 12", "no id for the item"},
        {"\\equation(sum, numbering", "\\equation(numbering", "no id for the equation"},
        {"\\footnote(note){First", "\\footnote{First", "no id for the note"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        CHECK(edit_all(t, 3, edits[i].from, edits[i].to, edits[i].name));
    }
    CHECK(close_three(t));
    session_native = saved;
    puts("PASS an id given to text that stands leads there, and one taken away nowhere, equal to "
         "cold");
    return true;
}

#endif
