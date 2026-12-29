#ifndef LITRYN_KEPT_CELLS_CHECKS_H
#define LITRYN_KEPT_CELLS_CHECKS_H

/* An edit's captures of a text's caret cells, which keep the pages it passes over. Included by
 * test_publication_locality.c. */

/* Whether some cells of an index stand in another order by target, or by group, than painted. */
static bool cells_out_of_order(const litryn_native_edit *index, size_t count)
{
    size_t group = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_native_edit_cell c;
        CHECK(litryn_native_edit_read_cell(index, i, &c) == LITRYN_OK);
        if (litryn_native_edit_target_cell(index, i) != i || c.navigation_group < group)
        {
            return true;
        }
        group = c.navigation_group;
    }
    return false;
}

/* What stands elsewhere in the text than where it is painted: the pieces of formulas on earlier
 * lines, words given to a command and notes; and what stands where it is painted though it holds no
 * words: empty lines. Some of each on every page. After a letter near the start the text's capture
 * reads as many cells at any length, and after it and an Enter the publication's index reads
 * none. */
static bool orders_keep_their_cells(void)
{
    static const struct
    {
        const char *name, *head;
        const char *after, *part; /* After every eighth paragraph, and after every twelve. */
        bool trusted, painted;    /* Its cells stand as they are painted. */
    } documents[] = {
        {"empty lines", "", "\n\n\\blankline", "", false, true},
        {"broken formulas", "\\document(math-font: \"STIX Two Math\")\n",
         " \\(a + b + c + d + e + f + g + h + i + j + k + l + m + n + o + p + q + r + s + t + u\\)",
         "", false, false},
        {"words given to a command", "\\command(said, takes: inline){return doc.forward(body)}\n",
         " \\said{Words of its own.}", "", true, false},
        {"notes", "", "\\footnote{A note on it.}", "", false, false},
        {"notes after each part", "", "\\endnote{A note on it.}", "\\endnotes\n\n", false, false}};

    static unsigned char stix[1u << 20];
    size_t face = 0;
    CHECK(read_file("dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf", stix, sizeof(stix),
                    &face));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix, .length = face};
    for (size_t d = 0; d < sizeof(documents) / sizeof(*documents); ++d)
    {
        size_t checked[2];
        for (size_t length = 0; length < 2; ++length)
        {
            size_t n = (size_t)snprintf(
                source, CAP, "%s\\paginate(a,width:5in,height:4in,margin:1in){", documents[d].head);
            for (size_t i = 0; i < (length ? 72u : 24u); ++i)
            {
                n += (size_t)snprintf(
                    source + n, CAP - n,
                    "Paragraph %zu of a text on small pages, whose words fill two "
                    "of its lines, or three.%s\n\n%s",
                    i, i % 8 == 3 ? documents[d].after : "", i % 12 == 11 ? documents[d].part : "");
            }
            n += (size_t)snprintf(source + n, CAP - n, "}\n");
            CHECK(n < CAP);
            trust_sessions = documents[d].trusted;
            session t[3];
            CHECK(open_three(t, source, n, true));
            litryn_stage_work work = {0};
            t[0].native.work = &work;
            static const char *const edits[2][2] = {{"Paragraph 1 of", "Paragraph 1x of"},
                                                    {"Paragraph 2 of", "Paragraph 2\n\nof"}};
            for (size_t e = 0; e < 2; ++e)
            {
                work = (litryn_stage_work){0};
                CHECK(edit_all(t, 3, edits[e][0], edits[e][1], documents[d].name));
                litryn_live_snapshot snap;
                litryn_native_edit_view view;
                CHECK(litryn_editor_session_snapshot(t[0].s, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
                CHECK(view.pages > 4 &&
                      cells_out_of_order(snap.interaction, view.count) != documents[d].painted);
                CHECK(!view.checked_cells && work.checked_cells);
                checked[length] = e ? checked[length] : work.checked_cells;
            }
            CHECK(close_three(t));
            trust_sessions = false;
        }
        CHECK(checked[0] == checked[1]);
    }
    session_native = saved;
    puts("PASS cells painted in another order than their text's are read where they are made");
    return true;
}

/* `text` with paragraph `i`'s number at each '#'. */
static void numbered(char *out, size_t room, const char *text, size_t i)
{
    size_t n = 0;
    for (; *text && n + 2 < room; ++text)
    {
        n += (size_t)(*text == '#' ? snprintf(out + n, room - n, "%zu", i)
                                   : snprintf(out + n, room - n, "%c", *text));
    }
    out[n] = 0;
}

/* A line kept from the last publication takes the word, sentence and paragraph edges that the rest
 * of its paragraph gives it: edits that leave a line as it is and change what stands beside it, on
 * its page and on the next, are equal to cold. */
static bool kept_lines_take_their_edges(void)
{
#define WIDE "mmmmmmmmmmmmmmmm" /* One to a line. */
#define PARTS "\xc2\xad"        /* A soft hyphen, where a line ends within a word. */

    static const struct
    {
        const char *from, *to;
    } edits[] = {
        {" E#" WIDE, " e#" WIDE},                 /* A sentence goes on over the line's end, */
        {" e#" WIDE, " E#" WIDE},                 /* and ends there again. */
        {PARTS WIDE " C#", PARTS "(" WIDE " C#"}, /* A word ends at its hyphen, */
        {PARTS "(" WIDE " C#", PARTS WIDE " C#"}, /* and goes on over it again. */
        {" F#" WIDE, ""},                         /* The last line goes, */
        {"E#" WIDE, "E#" WIDE " F#" WIDE},        /* and comes back. */
        {" C#" WIDE, "\n\nC#" WIDE},              /* An Enter where a line begins, */
        {"\n\nC#" WIDE, " C#" WIDE}               /* and the Backspace after it. */
    };

    size_t n = (size_t)snprintf(source, CAP,
                                "\\style(basic, align: start)\n\\document(style: basic)\n"
                                "\\paginate(a,width:5in,height:3.8in,margin:1in){");
    for (size_t i = 0; i < 6; ++i)
    {
        char text[512];
        numbered(text, sizeof(text),
                 "A#" WIDE " B#" WIDE PARTS WIDE " C#" WIDE " D#" WIDE ". E#" WIDE " F#" WIDE
                 "\n\n\\blankline\n\nA line between.\n\n",
                 i);
        n += (size_t)snprintf(source + n, CAP - n, "%s", text);
    }
    n += (size_t)snprintf(source + n, CAP - n, "}\n");
    CHECK(n < CAP);
    session t[2];
    CHECK(open_sessions(t, 2, source, n, true));
    for (size_t i = 1; i < 4; ++i)
    {
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            char from[128];
            char to[128];
            numbered(from, sizeof(from), edits[e].from, i);
            numbered(to, sizeof(to), edits[e].to, i);
            CHECK(edit_all(t, 2, from, to, "a kept line's edges"));
        }
    }
    CHECK(close_sessions(t, 2));
#undef PARTS
#undef WIDE
    puts("PASS a kept line takes the edges its paragraph's other lines give it");
    return true;
}

#endif
