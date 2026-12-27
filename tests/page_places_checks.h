/* Labels and the first placed lines of headings, figures and tables, kept with their paragraphs
 * (litryn_native_places), included by test_publication_locality.c. */

/* A story of 48 paragraphs over some twenty pages: labelled headings, a table, a figure in a line
 * as a margin note and a footnote; with `all`, a captioned figure and references to the labels
 * too. */
static size_t places_story(char *text, size_t room, bool all)
{
    size_t n = (size_t)snprintf(text, room, "\\paginate(s, width: 4in, height: 3in){");
    for (int p = 0; p < 48; ++p)
    {
        if (p % 8 == 0)
        {
            n +=
                (size_t)snprintf(text + n, room - n, "\\heading(h%d, level: 1){Part %d}\n\n", p, p);
        }
        n += (size_t)snprintf(text + n, room - n,
                              "Paragraph %d has enough words to wrap across several lines of the "
                              "page, and then some more words.\n\n",
                              p);
        if (p == 10 && all)
        {
            n += (size_t)snprintf(text + n, room - n,
                                  "\\figure(f1){\\rectangle(width: 1in, height: 0.3in, fill: "
                                  "black)\n\\caption{A figure.}}\n\n");
        }
        if (p == 20)
        {
            n += (size_t)snprintf(text + n, room - n, "\\table(t1){\\row{a | b}}\n\n");
        }
        if (p == 26)
        {
            n += (size_t)snprintf(text + n, room - n,
                                  "In a line\\figure(m1, anchor: inside){\\rectangle(width: 0.3in, "
                                  "height: 0.2in, fill: black)} it sits.\n\n");
        }
        if (p == 30)
        {
            n += (size_t)snprintf(text + n, room - n,
                                  "Noted here.\\footnote{A note on the thirtieth.}\n\n");
        }
        if (p == 36 && all)
        {
            n += (size_t)snprintf(text + n, room - n,
                                  "See \\ref(h8, show: page), \\ref(f1, show: page) and "
                                  "\\ref(t1).\n\n");
        }
    }
    return n + (size_t)snprintf(text + n, room - n, "End.}\n");
}

/* The semantic lists' work of the reusing session's last publication: a letter reads its own
 * paragraph and the one after it, every other paragraph's places are taken (copied) from the last
 * capture's, and no line is read. */
static bool places_read_one_paragraph(const litryn_stage_work *work, const char *name)
{
    const litryn_stage_count *c = &work->stage[LITRYN_STAGE_SEMANTICS];
    if (c->made > 6 || !c->copied || c->walked)
        fprintf(stderr, "%s: semantics made %zu copied %zu walked %zu\n", name, c->made, c->copied,
                c->walked);
    CHECK(c->made <= 6 && c->copied && !c->walked);
    return true;
}

/* Labels and placed headings, figures and tables over the story's pages (places_story): each edit
 * reads again the paragraphs it changed and takes every other paragraph's places from the last
 * capture's, and the labels and placed entries agree with the walk of every line (the
 * verifying session) and cold: a letter, a letter in a heading, a label changed, a heading added,
 * a paragraph split near the start and joined again, a letter beside the margin figure, in its
 * line and in a note. With a captioned figure and references (`all`) the semantic lists are read
 * whole, and so are the places; they agree all the same. */
static bool places_follow_their_paragraphs(bool all)
{
    static char text[32 * 1024];
    const size_t n = places_story(text, sizeof(text), all);
    session t[3];
    CHECK(open_three(t, text, n, true));
    litryn_stage_work work = {0};
    t[0].native.work = &work;
    CHECK(edit_all(t, 3, "Paragraph 40 has", "Paragraph 40z has", "a letter on a later page"));
    CHECK(all || places_read_one_paragraph(&work, "a letter on a later page"));
    CHECK(edit_all(t, 3, "Part 16}", "Part 16z}", "a letter in a heading"));
    CHECK(edit_all(t, 3, "\\heading(h40,", "\\heading(h40x,", "a label changed"));
    CHECK(edit_all(t, 3, "Paragraph 44 has", "\\heading(h44, level: 1){Added}\n\nParagraph 44 has",
                   "a heading added"));
    CHECK(edit_all(t, 3, "Paragraph 1 has enough", "Paragraph 1 has\n\nenough",
                   "a split near the start"));
    CHECK(edit_all(t, 3, "Paragraph 1 has\n\nenough", "Paragraph 1 has enough",
                   "a join near the start"));
    CHECK(
        edit_all(t, 3, "Paragraph 26 has", "Paragraph 26z has", "a letter beside a margin figure"));
    CHECK(edit_all(t, 3, "In a line", "In a linez", "a letter before a margin figure"));
    CHECK(edit_all(t, 3, "A note on the", "A note onz the", "a letter in a note"));
    work = (litryn_stage_work){0};
    CHECK(edit_all(t, 3, "Paragraph 2 has", "Paragraph 2z has", "a letter on the first page"));
    CHECK(all || places_read_one_paragraph(&work, "a letter on the first page"));
    t[0].native.work = NULL;
    CHECK(close_three(t));
    printf("PASS labels and placed headings, figures and tables follow their paragraphs%s: each "
           "edit reads the paragraphs it changed, and all agree with the walk of every line and "
           "cold\n",
           all ? ", beside a captioned figure and references" : "");
    return true;
}
