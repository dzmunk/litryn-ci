#ifndef LITRYN_KEPT_TEXT_CHECKS_H
#define LITRYN_KEPT_TEXT_CHECKS_H
/* Included by test_publication_locality.c after its sessions and edits. */

/* One edit of a document, an Undo with no `from`, and how many of its texts' realizations and views
 * are made from the last ones kept, whatever was edited between. */
typedef struct kept_text_edit
{
    const char *name, *from, *to;
    size_t taken;
} kept_text_edit;

/* `body` as `out`, each `<name>` in it written as three paragraphs that say the name. */
static bool kept_text_document(const char *body, char *out, size_t size)
{
    size_t n = 0;
    while (*body)
    {
        const char *end = *body == '<' ? strchr(body, '>') : NULL;
        const int name = end ? (int)(end - body) - 1 : 0;
        const int made =
            end ? snprintf(out + n, size - n,
                           "First words of %.*s, and enough of them that the line goes on.\n\n"
                           "Middle words of %.*s.\n\nLast words of %.*s.\n\n",
                           name, body + 1, name, body + 1, name, body + 1)
                : snprintf(out + n, size - n, "%c", *body);
        CHECK(made > 0 && (size_t)made < size - n);
        n += (size_t)made;
        body = end ? end + 1 : body + 1;
    }
    return true;
}

static bool kept_text_edits(const char *body, const kept_text_edit *edits, size_t count)
{
    static char text[4096];
    CHECK(kept_text_document(body, text, sizeof(text)));
    session t[3];
    CHECK(open_three(t, text, strlen(text), true));
    for (size_t e = 0; e < count; ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        for (size_t i = 0; i < 2; ++i)
        {
            size_t counts[19] = {0};
            CHECK(reuse_tuple(t[i].s, "paragraphEdits", counts, 19) == 19);
            const size_t realized = counts[13 + LITRYN_PARAGRAPH_STAGE_REALIZATION];
            const size_t viewed = counts[13 + LITRYN_PARAGRAPH_STAGE_VIEW];
            if (realized != edits[e].taken || viewed != edits[e].taken)
                fprintf(stderr, "%s: realization taken %zu, view %zu, not %zu in session %zu\n",
                        edits[e].name, realized, viewed, edits[e].taken, i);
            CHECK(realized == edits[e].taken && viewed == edits[e].taken);
        }
    }
    CHECK(close_three(t));
    return true;
}

/* A text is made from the last result kept of it, whatever was edited since (PUBLISHING "What
 * changed between two results"): one of two texts after letters in the other, one an edit gives the
 * first use of a value, and one showing what another holds. */
static bool kept_texts_in_turn(void)
{
    static const kept_text_edit edits[] = {
        {"a letter in the first text", "Middle words of one", "Middle xwords of one", 1},
        {"one in the second after it", "Middle words of two", "Middle xwords of two", 1},
        {"another in the first", "Last words of one", "Last xwords of one", 1},
        {"a paragraph in the second", "Last words of two", "Last\n\nwords of two", 1},
        {"the first's letter gone", "Middle xwords of one", "Middle words of one", 1},
        {"the second's paragraph joined", "Last\n\nwords of two", "Last words of two", 1},
        {"a shape on a page moved", "x: 1in", "x: 2in", 0},
        {"a letter in the second after it", "First words of two", "First xwords of two", 1},
        {"a title the second shows", "Tides}", "Tides and more}", 2},
        {"a heading before it", "\\heading(id: first)", "\\heading{New}\n\n\\heading(id: first)",
         2},
        {"that heading gone", "\\heading{New}\n\n", "", 2},
        {"the first use of a value", "Middle words of one", "Middle \\total words of one", 1},
        {"a letter after it", "Last xwords of one", "Last xywords of one", 1},
        {"a letter in the second", "Last words of two", "Last xwords of two", 1},
        {"that undone", NULL, NULL, 1},
        {"the first's letter undone", NULL, NULL, 1},
        {"the value's use undone", NULL, NULL, 1},
        {"the heading put back", NULL, NULL, 2},
    };
    return kept_text_edits("\\document(font-family: \"Tinos\", font-size: 12pt)\n"
                           "\\style(for: \\heading, numbering: \"{n}\")\n"
                           "\\let(total: 7, other: 9)\n"
                           "\\paginate(one){\\heading(id: first){Tides}\n\n<one>}\n"
                           "\\paginate(two){<two>It is told in \\ref(first, show: title) as "
                           "\\ref(first, show: number).\n\nAnd that is all.\n\n}\n"
                           "\\page{\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, "
                           "fill: black)}\n",
                           edits, sizeof(edits) / sizeof(*edits));
}

/* So is a text beside pages and frames that moved, came or went. Where what its own declaration
 * says of it changed, it is made whole and the others stand as they are, and where what every text
 * reads did, all are made whole. */
static bool kept_texts_beside_frames(void)
{
    static const kept_text_edit edits[] = {
        {"a letter in a frame", "Middle words of the frame", "Middle xwords of the frame", 1},
        {"a letter beside it", "Middle words of one", "Middle xwords of one", 1},
        {"another in the frame", "Last words of the frame", "Last xwords of the frame", 1},
        {"a letter in a threaded text", "Middle words of the story", "Middle xwords of the story",
         1},
        {"a frame of it moved", "y: 3in", "y: 4in", 1},
        {"a page with a text before all others", "\"{n}\")",
         "\"{n}\")\n\\page{\\frame(id: d, x: 1in, y: 1in, width: 2in, height: 1in){Framed first.}}",
         3},
        {"a letter in that text", "Framed first", "Framed xfirst", 1},
        {"an option of one text's own", "\\paginate(one)", "\\paginate(one, width: 5in)", 0},
        {"a letter in it after that", "Middle xwords of one", "Middle xywords of one", 1},
        {"a letter in the frame after that", "First words of the frame",
         "First xwords of the frame", 1},
        {"what every text reads", "numbering: \"{n}\"", "numbering: \"{n}.\"", 0},
        {"a letter after that", "Last words of the story", "Last xwords of the story", 1},
    };
    return kept_text_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\style(for: \\heading, numbering: \"{n}\")\n"
        "\\paginate(one){<one>}\n"
        "\\page{\\frame(id: a, x: 1in, y: 1in, width: 3in, height: 3in){<the frame>}}\n"
        "\\story(long, through: [b, c]){<the story>}\n"
        "\\page{\n"
        "  \\frame(id: b, x: 1in, y: 1in, width: 3in, height: 1in)\n"
        "  \\frame(id: c, x: 1in, y: 3in, width: 3in, height: 5in)\n"
        "}\n",
        edits, sizeof(edits) / sizeof(*edits));
}

/* An id or a style of the document's that another text names too. */
static bool kept_texts_of_shared_names(void)
{
    static const kept_text_edit edits[] = {
        {"a letter in the text with an id", "Middle words of two", "Middle xwords of two", 1},
        {"the same id given in the text before it", "\\heading{Tides}",
         "\\heading(id: second){Tides}", 2},
        {"a letter in that text", "Middle words of one", "Middle xwords of one", 1},
        {"a letter in the later one", "Last words of two", "Last xwords of two", 1},
        {"the earlier id gone", "\\heading(id: second){Tides}", "\\heading{Tides}", 2},
        {"a letter in the later one again", "First words of two", "First xwords of two", 1},
        {"a style another text is set in renamed", "\\style(quiet,", "\\style(calm,", 0},
        {"that name back", "\\style(calm,", "\\style(quiet,", 0},
    };
    return kept_text_edits("\\document(font-family: \"Tinos\", font-size: 12pt)\n"
                           "\\style(for: \\heading, numbering: \"{n}\")\n"
                           "\\style(quiet, font-size: 9pt)\n"
                           "\\paginate(one){\\heading{Tides}\n\n<one>}\n"
                           "\\paginate(two){\\heading(id: second){Rivers}\n\n<two>"
                           "\\block(style: quiet){It is told in \\ref(second) alone.}\n\n"
                           "And that is all.\n\n}\n",
                           edits, sizeof(edits) / sizeof(*edits));
}

/* A frame's text is made whole when its page turns to the other side, though the edit that turned
 * it is in that text alone: a title it holds takes the text before it, which shows it, onto another
 * page, and back. */
static bool kept_texts_on_the_other_side(void)
{
    static const char tides[] = "{Tides}";
    static const char longer[] =
        "{Tides, and all there is to say of them in a title that goes on for as long as this one "
        "does, line after line, so that the words before it no longer fit on the page they were "
        "on and go on to the next one, where there is room enough for the rest of what they say "
        "of it, and for the few words that stand after it too}";
    static const kept_text_edit edits[] = {
        {"a letter in the frame", "Middle words of the frame", "Middle xwords of the frame", 1},
        {"its title longer by a page of the text before it", tides, longer, 1},
        {"a letter in it there", "Last words of the frame", "Last xwords of the frame", 1},
        {"the title as it was", longer, tides, 1},
        {"a letter in it again", "First words of the frame", "First xwords of the frame", 1},
    };
    return kept_text_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt, binding: left)\n"
        "\\paginate(front, width: 3in, height: 2in, margin: 0.25in){It is told in "
        "\\ref(tides, show: title), and in no other place.}\n"
        "\\page{\\frame(id: plate, x: 1in, y: 1in, width: 6in, height: 9in)"
        "{\\heading(id: tides){Tides}\n\n"
        "\\block(align: outside, protrusion: true){Set on the outside.}\n\n<the frame>}}\n",
        edits, sizeof(edits) / sizeof(*edits));
}

/* What stands on a page follows the page, though no byte of its own changes: a page with no text
 * takes its new size, and a running head reads the text its page comes to belong to, of whose
 * headings none stands before it. */
static bool kept_texts_on_changed_pages(void)
{
    static const kept_text_edit sizes[] = {
        {"a page with no text wider", "width: 5in", "width: 6in", 0},
        {"a letter after it", "Middle words of two", "Middle xwords of two", 1},
        {"that page lower", "height: 4in", "height: 3in", 0},
        {"that undone", NULL, NULL, 0},
    };
    CHECK(kept_text_edits("\\document(font-family: \"Tinos\", font-size: 12pt)\n"
                          "\\paginate(one){<one>}\n"
                          "\\page(plate, width: 5in, height: 4in){\\rectangle(x: 1in, y: 1in, "
                          "width: 1in, height: 1in, fill: black)}\n"
                          "\\paginate(two){<two>}\n",
                          sizes, sizeof(sizes) / sizeof(*sizes)));
    static const char after[] =
        "}\n\\page(plate, header: {Under \\ref(\\heading(level: 1), show: title) here})";
    static const char within[] =
        "\\page(plate, header: {Under \\ref(\\heading(level: 1), show: title) here})}";
    static const kept_text_edit owners[] = {
        {"a page taken into the text before it", after, within, 0},
        {"a letter in that text", "Middle words of two", "Middle xwords of two", 1},
        {"the page out of it", within, after, 0},
        {"that undone", NULL, NULL, 0},
    };
    return kept_text_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\paginate(one){\\heading(level: 1){Tides}\n\n<one>}\n"
        "\\paginate(two){<two>}\n"
        "\\page(plate, header: {Under \\ref(\\heading(level: 1), show: title) here})\n"
        "\\paginate(three){<three>}\n",
        owners, sizeof(owners) / sizeof(*owners));
}

/* A document of two texts of which the first holds what the second, or every page's header or
 * footer, says after it, and the edits to it. */
typedef struct kept_text_reader
{
    const char *options, *first, *second; /* Of \\document; before the first's words; after. */
    kept_text_edit edits[3];
} kept_text_reader;

/* What a text says of another's follows that one's edits, whether or not its own bytes change:
 * an entry's words, and whether it is listed; also of an entry an edit wrote anew as it was, with
 * the paragraph after it. That one is another node with the same words, by which its next change is
 * stated. Page numbers are left out where they would be asked for at every edit. */
static bool kept_texts_that_read_others(void)
{
    static const kept_text_reader readers[] = {
        {"",
         "\\heading{Tides}",
         "\\contents(page-numbers: false)",
         {{"a listed heading written anew", "}\n\nFirst ", "}\n\nFirst\n\n", 2},
          {"its title", "{Tides}", "{Tides and more}", 2},
          {"a letter beside it, which the list does not read", "Middle w", "Middle xw", 1}}},
        {"",
         "\\heading(id: tides){Tides}",
         "It is told in \\ref(tides, show: title).",
         {{"a heading referred to written anew", "}\n\nFirst ", "}\n\nFirst\n\n", 2},
          {"its title", "{Tides}", "{Tides and more}", 2}}},
        {", header: {\\ref(\\title)}",
         "\\title{Of water}",
         "",
         {{"the title a header shows", "{Of water}", "{Of all waters}", 1}}},
        {"",
         "\\heading(level: 1, contents: false){Tides}",
         "\\contents(page-numbers: false)",
         {{"a heading listed again", "contents: false", "contents: true", 2}}},
        {"",
         "\\figure{\\rectangle(width: 1in, height: 1in)\\caption{The shore}}",
         "\\contents(\\figure, page-numbers: false)",
         {{"a listed figure written anew", "}\n\nFirst ", "}\n\nFirst\n\n", 2},
          {"its caption", "{The shore}", "{The far shore}", 2}}},
        {"",
         "\\table{\\caption{The hours}\\row{a | b}}",
         "\\contents(\\table, page-numbers: false)",
         {{"a listed table written anew", "}\n\nFirst ", "}\n\nFirst\n\n", 2},
          {"its caption", "{The hours}", "{The late hours}", 2}}},
        {"",
         "\\figure(kind: plate){\\rectangle(width: 1in, height: 1in)\\caption{The shore}}",
         "\\contents(\\figure(kind: plate), page-numbers: false)",
         {{"a listed figure of another kind", "kind: plate", "kind: map", 2}}},
        {"",
         "\\heading(id: tides){Tides}",
         "It is on page \\ref(tides, show: page).",
         {{"a heading named by its page written anew", "}\n\nFirst ", "}\n\nFirst\n\n", 2},
          {"it on the next page", "\\heading(id", "Before.\\break(page)\n\n\\heading(id", 2}}},
        {"",
         "\\heading(id: tides, numbering: \"{n}1\", start: 3){Tides}",
         "It is told in \\ref(tides, show: number).",
         {{"a number elsewhere in the same label", "\"{n}1\", start: 3", "\"{n}\", start: 31", 2}}},
        {", footer: {\\ref(\\title)}",
         "\\title{Of water}",
         "It is called \\ref(\\title).",
         {{"the title a footer and a text show", "{Of water}", "{Of all waters}", 2}}},
        {", header: {\\ref(\\heading(level: 1), show: title, which: first)}",
         "\\heading{Tides}",
         "",
         {{"a running head's heading written anew", "}\n\nFirst ", "}\n\nFirst\n\n", 1},
          {"its title", "{Tides}", "{Tides and more}", 1}}},
    };
    for (size_t i = 0; i < sizeof(readers) / sizeof(*readers); ++i)
    {
        const kept_text_reader *r = &readers[i];
        char body[1024];
        const int made = snprintf(body, sizeof(body),
                                  "\\document(font-family: \"Tinos\", font-size: 12pt%s)\n"
                                  "\\style(for: \\heading, numbering: \"{n}\")\n"
                                  "\\style(for: \\figure, numbering: \"{n}\")\n"
                                  "\\paginate(one){%s\n\n<one>}\n"
                                  "\\paginate(two){<two>%s}\n",
                                  r->options, r->first, r->second);
        CHECK(made > 0 && (size_t)made < sizeof(body));
        size_t count = 0;
        while (count < sizeof(r->edits) / sizeof(*r->edits) && r->edits[count].name)
        {
            ++count;
        }
        CHECK(kept_text_edits(body, r->edits, count));
    }
    return true;
}

/* Every `from` in `text`, which has room for `size` bytes, becomes `to`. */
static bool kept_text_replace(char *text, size_t size, const char *from, const char *to)
{
    const size_t was = strlen(from), now = strlen(to);
    size_t count = 0;
    for (char *at = text; (at = strstr(at, from)) != NULL; at += now, ++count)
    {
        CHECK(strlen(text) - was + now < size);
        memmove(at + now, at + was, strlen(at + was) + 1);
        memcpy(at, to, now);
    }
    CHECK(count);
    return true;
}

/* The Book starter as it is shipped, but in the tests' own face, whose heaviest is bold. Each
 * left-hand page's head shows the title written in its text, each right-hand one its chapter's. */
static bool kept_texts_of_the_book(void)
{
    static const kept_text_edit edits[] = {
        {"the book's title", "Year}", "Long Year}", 1},
        {"a letter under its heads", "garden in January", "garden in  January", 1},
        {"its first chapter's title", "{Winter}", "{Late winter}", 1},
        {"the book's title as it was", "Long Year}", "Year}", 1},
        {"the title it had", NULL, NULL, 1},
    };
    static char book[4096];
    size_t length = 0;
    CHECK(read_file("examples/starters/book.litryn", (unsigned char *)book, sizeof(book), &length));
    book[length] = '\0';
    CHECK(kept_text_replace(book, sizeof(book), "\"Crimson Pro\"", "\"Tinos\""));
    CHECK(kept_text_replace(book, sizeof(book), "font-weight: 600", "font-weight: 700"));
    return kept_text_edits(book, edits, sizeof(edits) / sizeof(*edits));
}

static bool kept_texts_follow_other_edits(void)
{
    CHECK(kept_texts_that_read_others());
    CHECK(kept_texts_of_the_book());
    CHECK(kept_texts_in_turn());
    CHECK(kept_texts_beside_frames());
    CHECK(kept_texts_of_shared_names());
    CHECK(kept_texts_on_the_other_side());
    CHECK(kept_texts_on_changed_pages());
    puts("PASS a text is made from the last result kept of it, whatever was edited since");
    return true;
}

#endif
