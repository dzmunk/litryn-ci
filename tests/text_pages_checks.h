#ifndef LITRYN_TEXT_PAGES_CHECKS_H
#define LITRYN_TEXT_PAGES_CHECKS_H
/* Included by test_publication_locality.c after its sessions and edits. Each text is composed on
 * its own pages (PUBLISHING "A text's own pages"): pages that come and go elsewhere make none
 * again, and what a page is by its place in the publication reaches its texts. */

/* One edit of a document, an Undo with no `from`, and how many of its texts its last composition
 * makes again; SIZE_MAX where an object of one text that others go round takes more than one. */
typedef struct text_pages_edit
{
    const char *name, *from, *to;
    size_t made;
} text_pages_edit;

/* Words enough for about `lines` lines of a measure of four inches. */
#define PAGE_WORDS \
    "The tide went out past the bar and left the boats lying on their sides in the mud, and the " \
    "gulls walked between them until the water came again. "

static bool text_pages_edits(const char *text, const text_pages_edit *edits, size_t count)
{
    session t[3];
    CHECK(open_three(t, text, strlen(text), true));
    bool as_said = true;
    for (size_t e = 0; e < count; ++e)
    {
        CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t made = t[i].report.stories_evaluated;
            if (edits[e].made != SIZE_MAX && made != edits[e].made)
            {
                fprintf(stderr, "%s: %zu texts composed, not %zu, in session %zu\n", edits[e].name,
                        made, edits[e].made, i);
                as_said = false;
            }
        }
    }
    CHECK(as_said && close_three(t));
    return true;
}

/* A text that begins on a left page and turns its words and margins outward, between a page and
 * another text. A page before it turns it over; one after it, or between it and the next, does
 * not concern it. */
static bool texts_by_their_side(void)
{
    static const text_pages_edit edits[] = {
        {"a letter in the first text", "Outer words", "Outer xwords", 1},
        {"a page after them all", "Second.}", "Second.}\n\\page(last, width: 6in, height: 8in)", 0},
        {"a page between them", "\\paginate(two",
         "\\page(mid, width: 6in, height: 8in)\n"
         "\\paginate(two",
         1},
        {"a letter in the first after it", "Last of one", "Last xof one", 1},
        {"a page before them all", "\\page(cover",
         "\\page(front, width: 6in, height: 8in)\n"
         "\\page(cover",
         2},
        {"the page between them gone", "\\page(mid, width: 6in, height: 8in)\n", "", 1},
        {"the page before them gone", "\\page(front, width: 6in, height: 8in)\n", "", 2},
        {"the page after them gone", "\n\\page(last, width: 6in, height: 8in)", "", 0},
        {"that undone", NULL, NULL, 0},
        {"bound on the other side", "binding: left", "binding: right", 2},
    };
    return text_pages_edits("\\document(font-family: \"Tinos\", font-size: 12pt, binding: left)\n"
                            "\\page(cover, width: 6in, height: 8in)\n"
                            "\\paginate(one, width: 6in, height: 8in, "
                            "margin: (inside: 1.5in, outside: 0.5in, top: 1in, bottom: 1in)){"
                            "\\block(align: outside){Outer words.}\n\n" PAGE_WORDS
                            "\n\n" PAGE_WORDS PAGE_WORDS PAGE_WORDS
                            "\n\n\\block(break-before: page){On a page after.}\n\nLast of one.}\n"
                            "\\paginate(two, width: 6in, height: 8in, "
                            "margin: (inside: 1.5in, outside: 0.5in, top: 1in, bottom: 1in)){"
                            "\\block(align: outside){Turned.}\n\nSecond.}\n",
                            edits, sizeof(edits) / sizeof(*edits));
}

/* A text through frames on the second, fifth and ninth pages in another order, and texts between:
 * a page more or less among them is none of its own. */
static bool texts_through_scattered_frames(void)
{
    static const text_pages_edit edits[] = {
        {"a letter in the threaded text", "Told in three places", "Told xin three places", 1},
        {"a page among its own", "\\page(p6)", "\\page(p6)\n\\page(more)", 0},
        {"a letter in it after that", "Told xin", "Told in", 1},
        {"a page before all", "\\page(p1)", "\\page(p0)\n\\page(p1)", 0},
        {"a text's own page more", "Between.}", "Between.\n\n\\block(break-before: page){And on.}}",
         1},
        {"a letter in it after that", "Told in", "Told xin", 1},
        {"a frame more on a page before them", "\\page(p1)",
         "\\page(p1){\\frame(front, x: 1in, y: 1in, width: 1in, height: 1in)}", 0},
        {"the pages gone", "\\page(p6)\n\\page(more)", "", 0},
        {"one of its frames lower", "x: 1in, y: 1in, width: 2in, height: 0.4in",
         "x: 1in, y: 2in, width: 2in, height: 0.4in", 1},
        {"its frames in another order", "through: [nine, two, five]", "through: [two, five, nine]",
         1},
        {"that undone", NULL, NULL, 1},
        {"one of its frames gone", ", five]", "]", 1},
    };
    return text_pages_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
        "\\page(p1)\n"
        "\\page(p2){\\frame(two, x: 1in, y: 1in, width: 2in, height: 0.4in)}\n"
        "\\page(p3)\n"
        "\\paginate(between, margin: 1in){Between.}\n"
        "\\page(p5){\\frame(five, x: 1in, y: 3in, width: 2in, height: 1.5in)"
        "\\frame(other, x: 1in, y: 1in, width: 2in, height: 1in){In the way.}}\n"
        "\\page(p6)\n"
        "\\page(p7)\n"
        "\\page(p8)\n"
        "\\page(p9){\\frame(nine, x: 1in, y: 1in, width: 2in, height: 0.6in)}\n"
        "\\story(thread, through: [nine, two, five]){Told in three places. " PAGE_WORDS "\n\nIts "
        "end.}\n",
        edits, sizeof(edits) / sizeof(*edits));
}

/* Two texts on one page, one of which goes on elsewhere or has more words than its frames hold:
 * what of it stands elsewhere, or nowhere, leaves the page they share as it is. */
static bool texts_on_one_page(void)
{
    static const text_pages_edit edits[] = {
        {"a frame more for one of them on another page", "[second]", "[second, third]", 1},
        {"that undone", NULL, NULL, 1},
        {"a letter in the other", "Second words", "Second xwords", 1},
        {"two paragraphs one that its frame does not hold", "Left over.\n\nAnd", "Left over. And",
         1},
        {"a letter in the other after it", "Second xwords", "Second words", 1},
        {"that page before the one they share", "[second]", "[third, second]", 1},
        {"a letter in the first after it", "First words", "First xwords", 1},
        {"the other page's frame lower", "\\page(q){\\frame(third, x: 1in, y: 1in",
         "\\page(q){\\frame(third, x: 1in, y: 2in", 1},
        {"a page between them", "\\page(q", "\\page(more)\n\\page(q", 0},
        {"the frame they share gone from it", "[third, second]", "[third]", 1},
    };
    return text_pages_edits("\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                            "\\page(p){\\frame(first, x: 1in, y: 1in, width: 3in, height: 1in)"
                            "\\frame(second, x: 1in, y: 3in, width: 3in, height: 2in)}\n"
                            "\\page(q){\\frame(third, x: 1in, y: 1in, width: 3in, height: 1in)}\n"
                            "\\story(one, through: [first]){First words. " PAGE_WORDS PAGE_WORDS
                            "\n\nLeft over.\n\nAnd last.}\n"
                            "\\story(two, through: [second]){Second words.}\n",
                            edits, sizeof(edits) / sizeof(*edits));
}

/* A line of each of two texts on one page, whose frames change places in its paint: each keeps
 * what it is, and the page's lines are told apart by whose they are. */
static bool texts_whose_frames_change_places(void)
{
#define LOWER "\\frame(lower, x: 1in, y: 3in, width: 3in, height: 1in)"
#define UPPER "\\frame(upper, x: 1in, y: 1in, width: 3in, height: 1in)"
    static const text_pages_edit edits[] = {
        {"a letter in one of them", "In the upper", "In xthe upper", 1},
        {"their frames in the other order", UPPER LOWER, LOWER UPPER, 0},
        {"an object before them both", "\\page(p){",
         "\\page(p){\\rectangle(x: 1in, y: 5in, width: 1in, height: 1in, fill: black)", 0},
        {"a letter in the other", "Below it", "Below xit", 1},
        {"the object over the first of them", LOWER UPPER,
         LOWER "\\rectangle(x: 2in, y: 5in, width: 1in, height: 1in, fill: black)" UPPER, 0},
        {"that undone", NULL, NULL, 0},
    };
    return text_pages_edits("\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                            "\\page(p){" UPPER LOWER "}\n"
                            "\\story(one, through: [upper]){In the upper frame.}\n"
                            "\\story(two, through: [lower]){Below it the other.}\n",
                            edits, sizeof(edits) / sizeof(*edits));
#undef LOWER
#undef UPPER
}

/* Shapes on a page and objects of one text that another goes round, on pages of its own, with
 * pages before them. */
static bool texts_round_what_stands_on_their_pages(void)
{
    static const text_pages_edit edits[] = {
        {"a letter in the text round a shape", "The tide", "The low tide", SIZE_MAX},
        {"a page before them", "\\page(p1", "\\page(p0, size: a5)\n\\page(p1", SIZE_MAX},
        {"the shape moved", "\\rectangle(x: 1in, y: 1.2in", "\\rectangle(x: 2in, y: 1.2in",
         SIZE_MAX},
        {"an object of a text away from the other", "x: 1.25in, y: 0.7in, wrap",
         "x: 0in, y: 0.7in, wrap", SIZE_MAX},
        {"and back on it", "x: 0in, y: 0.7in, wrap", "x: 1.25in, y: 0.7in, wrap", SIZE_MAX},
        {"a page between them", "\\page(p2", "\\page(p1b, size: a5)\n\\page(p2", SIZE_MAX},
        {"a letter in the text that holds it", "Short words", "Short xwords", SIZE_MAX},
        {"a letter in the text round it", "Right of it", "Right xof it", SIZE_MAX},
        {"the page before them gone", "\\page(p0, size: a5)\n", "", SIZE_MAX},
    };
    return text_pages_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\artwork(slab){\\rectangle(width: 0.75in, height: 0.75in, fill: black)}\n"
        "\\page(p1, size: a5){\\frame(f, x: 0.5in, y: 1in, width: 4in, height: 3in)"
        "\\rectangle(x: 1in, y: 1.2in, width: 1in, height: 0.5in, fill: black, wrap: bounds)}\n"
        "\\page(p2, size: a5){\\frame(left, x: 0.75in, y: 0.75in, width: 1.625in, height: 6.5in)"
        "\\frame(right, x: 2.625in, y: 0.75in, width: 1.625in, height: 6.5in)}\n"
        "\\story(round, through: [f]){" PAGE_WORDS PAGE_WORDS "}\n"
        "\\story(a, through: [left]){Short words.\n\n"
        "\\slab(anchor: above, align: start, x: 1.25in, y: 0.7in, wrap: bounds)\n\n" PAGE_WORDS
        "}\n"
        "\\story(b, through: [right]){Right of it. " PAGE_WORDS PAGE_WORDS "}\n",
        edits, sizeof(edits) / sizeof(*edits));
}

/* A page written in a text's own words, whose place an edit before it moves, and the text after
 * it, under headers that name nothing of their page. */
static bool texts_with_a_page_written_in_them(void)
{
    static const text_pages_edit edits[] = {
        {"a letter before the page", "Before it", "Before xit", 1},
        {"a letter in a frame on the page", "In between", "In xbetween", 2},
        {"a page before all", "\\paginate(one", "\\page(front, size: a5)\n\\paginate(one", 0},
        {"a letter in the text after it", "Second.", "Second x.", 1},
        {"a paragraph more before the page", "Before xit.", "Before xit.\n\nAnd more.", 1},
        {"the page out of the text",
         "\\page(kept, size: a5){\\frame(id: g, x: 1in, y: 1in, "
         "width: 2in, height: 1in){In xbetween.}}\n\n",
         "", 2},
        {"that undone", NULL, NULL, 3},
        {"the header another", "Draft", "Final", 1},
    };
    return text_pages_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt, header: {Draft})\n"
        "\\paginate(one, size: a5){Before it.\n\n"
        "\\page(kept, size: a5){\\frame(id: g, x: 1in, y: 1in, width: 2in, height: 1in)"
        "{In between.}}\n\n"
        "After it. " PAGE_WORDS PAGE_WORDS "\n\n\\block(break-before: page){On its last page.}}\n"
        "\\paginate(two, size: a5){Second.}\n",
        edits, sizeof(edits) / sizeof(*edits));
}

/* What a header shows of its page alone tells whether it is composed again: its number, how many
 * there are, the heading it stands under. */
static bool headers_by_what_they_show(void)
{
    static const char plain[] =
        "\\document(font-family: \"Tinos\", font-size: 12pt, header: {%s})\n"
        "\\paginate(one, size: a5){First words.\n\n\\block(break-before: page){Second words.}}\n"
        "\\paginate(two, size: a5){\\heading(level: 1){Later}Third words.}\n"
        "\\let(end: 1)\n";

    static const struct
    {
        const char *shows;
        size_t page, gone; /* Texts composed for a page more after the last, and with it gone. */
    } headers[] = {
        {"Draft", 0, 0},
        {"Page \\page-number", 1, 0},
        {"Page \\page-number of \\page-count", 4, 3},
        {"\\ref(\\heading(level: 1), show: title)", 1, 0},
    };

    for (size_t i = 0; i < sizeof(headers) / sizeof(*headers); ++i)
    {
        char text[1024];
        const int n = snprintf(text, sizeof(text), plain, headers[i].shows);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        const text_pages_edit edits[] = {
            {"a letter in the text", "First words", "First xwords", 1},
            {"a page more", "\\let(end", "\\page(last, size: a5)\n\\let(end", headers[i].page},
            {"a letter after it", "First xwords", "First words", 1},
            {"that page gone", "\\page(last, size: a5)\n", "", headers[i].gone},
        };
        CHECK(text_pages_edits(text, edits, sizeof(edits) / sizeof(*edits)));
    }
    return true;
}

/* Pages with headers of their own, one of them more, before the others or after them. */
static bool pages_with_their_own_headers(void)
{
    static const text_pages_edit edits[] = {
        {"one before them", "\\page(p", "\\page(o, header: {Before})\n\\page(p", 1},
        {"a letter in a text after it", "Words", "Wordsx", 1},
        {"one after them", "\\let(end", "\\page(r, header: {After})\n\\let(end", 1},
        {"another header for the second", "{Second}", "{Other}", 1},
        {"the first gone", "\\page(o, header: {Before})\n", "", 0},
        {"that undone", NULL, NULL, 1},
    };
    return text_pages_edits("\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                            "\\page(p, header: {First}){"
                            "\\frame(id: g, x: 1in, y: 1in, width: 2in, height: 1in){Words.}}\n"
                            "\\page(q, header: {Second})\n"
                            "\\let(end: 1)\n",
                            edits, sizeof(edits) / sizeof(*edits));
}

/* A text whose only page goes and comes again: its headings, notes and captions have a number only
 * while it stands on one. The page stands beside the text, so that taking it away joins no two
 * other declarations, which every text is made again for as a whole: here each paragraph is taken
 * where the numbers it shows stand. */
static bool a_text_without_pages(void)
{
    static const text_pages_edit edits[] = {
        {"its page gone", "\\page(p){\\frame(f, x: 1in, y: 1in, width: 3in, height: 4in)}\n", "",
         1},
        {"a letter in it", "Words", "Wordsx", 1},
        {"that undone", NULL, NULL, 1},
        {"its page again", NULL, NULL, 1},
        {"a letter in it on its page", "Words", "Wordsx", 1},
    };
    return text_pages_edits("\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                            "\\style(for: \\heading(level: 1), numbering: \"1.\")\n"
                            "\\page(p){\\frame(f, x: 1in, y: 1in, width: 3in, height: 4in)}\n"
                            "\\story(s, through: [f]){\\heading(level: 1){Part}\n\nWords"
                            "\\footnote{Noted.} there.\n\n\\figure{\\rectangle(width: 0.5in, "
                            "height: 0.3in, fill: black)\\caption{Shown}}}\n",
                            edits, sizeof(edits) / sizeof(*edits));
}

/* What a page has that no frame of a text says: its margins, which a margin note must stand
 * within, its paper's size, and which text a running head on it belongs to. */
static bool texts_by_their_page(void)
{
    static const text_pages_edit margins[] = {
        {"a margin the note does not stand in", "margin: 0.25in", "margin: 3in", 1},
        {"a letter after that", "Noted", "Noted x", 1},
        {"the margin back", "margin: 3in", "margin: 0.25in", 1},
        {"a paper too narrow for the note", "\\page(p, width: 6in", "\\page(p, width: 4.1in", 1},
        {"that undone", NULL, NULL, 1},
        {"another page's margin", "margin: 0.5in", "margin: 1in", 1},
        {"the first page's", "margin: 1.5in", "margin: 1in", 0},
        {"the first page's size, the measure of a line no frame has room for", "width: 7in",
         "width: 6in", 2},
    };
    CHECK(text_pages_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\page(cover, width: 7in, height: 5in, margin: 1.5in)\n"
        "\\page(p, width: 6in, height: 5in, margin: 0.25in){"
        "\\frame(f, x: 1in, y: 1in, width: 3in, height: 3.5in)}\n"
        "\\page(q, width: 6in, height: 5in, margin: 0.5in){"
        "\\frame(id: g, x: 1in, y: 1in, width: 3in, height: 3in){Beside.}}\n"
        "\\story(s, through: [f]){" PAGE_WORDS "\n\nNoted "
        "\\group(anchor: outside, width: 0.5in, height: 0.3in){\\rectangle(width: 0.5in, "
        "height: 0.3in, fill: black)} here and on. " PAGE_WORDS "}\n",
        margins, sizeof(margins) / sizeof(*margins)));
    static const text_pages_edit owners[] = {
        {"a letter in the text", "One words", "One xwords", 1},
        {"the page out of the first text and into the second",
         "\\page(kept, size: a5, header: {\\ref(\\heading(level: 1), show: title)})\n\n", "", 1},
        {"written in the second", "Two words.",
         "Two words.\n\n\\page(kept, size: a5, header: {\\ref(\\heading(level: 1), show: title)})"
         "\n\n",
         2},
        {"that undone", NULL, NULL, 1},
        {"and the first", NULL, NULL, 2},
    };
    return text_pages_edits(
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\paginate(one, size: a5){\\heading(level: 1){Ones}One words.\n\n"
        "\\page(kept, size: a5, header: {\\ref(\\heading(level: 1), show: title)})\n\n"
        "More of one.}\n"
        "\\paginate(two, size: a5){\\heading(level: 1){Twos}Two words.}\n",
        owners, sizeof(owners) / sizeof(*owners));
}

/* A page put in or taken away moves every page after it. Each keeps the paint it had under its
 * other number, whatever texts stand on it: only a page that shows something else is painted, and
 * where that is its header alone, as one with its page's number, the lines of its text are written
 * as they were. Its text's units in the packet are those it had. */
static bool moved_pages_keep_their_paint(void)
{
    /* How many pages each edit paints, none for a page that shows what another does; and under a
     * header with the page's number how many, and how many lines it draws on them: those the edit
     * wrote, and the last page's header, since every other number was drawn on the page that had
     * it. Then what of the packet is new: pages' own units (a page whose runs follow others than
     * before), and runs, each of one new line, and those under that header: the last page's too. */
    static const struct
    {
        const char *name, *from, *to;
        size_t painted, numbered, drawn;
        packet_news news;
        size_t numbered_runs;
    } moves[] = {
        {"a page put in after the first",
         "One ends.",
         "One ends.\n\n\\page(put, size: a5)",
         1,
         8,
         1,
         {1, 0, 0},
         1},
        {"another in the middle",
         "Four ends.",
         "Four ends.\n\n\\page(more, size: a5)",
         0,
         5,
         1,
         {0, 0, 0},
         1},
        {"a letter after both", "Six ends.", "Sixx ends.", 1, 1, 1, {0, 1, 1}, 1},
        {"a story's page before all",
         "\\paginate(one",
         "\\page(cover){\\frame(x: 1in, y: 1in, width: 3in, height: 1in){Its own.}}\n"
         "\\paginate(one",
         1,
         11,
         2,
         {2, 1, 1},
         2},
        {"that page gone", NULL, NULL, 0, 10, 0, {1, 0, 0}, 0},
        {"the letter gone", NULL, NULL, 1, 1, 1, {0, 1, 1}, 1},
        {"the page in the middle gone", NULL, NULL, 0, 4, 0, {0, 0, 0}, 0},
        {"the first page gone", NULL, NULL, 0, 7, 0, {0, 0, 0}, 0},
    };

    static const char *const words[] = {"One", "Two", "Three", "Four", "Five", "Six", "Seven"};
    static const char *const headers[] = {"", ", header: {Draft}", ", header: {\\ref(\\heading)}",
                                          ", header: {Page \\page-number}"};

    enum
    {
        NUMBERED = 3
    };

    for (size_t h = 0; h < sizeof(headers) / sizeof(*headers); ++h)
    {
        char text[4096];
        size_t n =
            (size_t)snprintf(text, sizeof(text),
                             "\\document(font-family: \"Tinos\", font-size: 12pt, size: a5%s)\n"
                             "\\paginate(one){\\heading(level: 1){Named}",
                             headers[h]);
        for (size_t p = 0; p < sizeof(words) / sizeof(*words); ++p)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  PAGE_WORDS "%s ends.\n\n\\break(page)\n\n", words[p]);
        }
        n += (size_t)snprintf(text + n, sizeof(text) - n, "The end.}\n");
        CHECK(n < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, n, true));
        litryn_serialization_profile sent = {0};
        t[0].native.serialization = &sent;
        packet_host host = {0};
        packet_news news;
        CHECK(packet_received(t[0].s, &host, &news));
        bool as_said = true;
        for (size_t e = 0; e < sizeof(moves) / sizeof(*moves); ++e)
        {
            CHECK(edit_all(t, 3, moves[e].from, moves[e].to, moves[e].name));
            const size_t painted = h == NUMBERED ? moves[e].numbered : moves[e].painted;
            if (sent.painted_pages != painted ||
                (h == NUMBERED && sent.drawn_lines != moves[e].drawn))
            {
                fprintf(stderr, "%s%s: %zu of %zu pages painted, not %zu, and %zu lines drawn\n",
                        moves[e].name, headers[h], sent.painted_pages, sent.pages, painted,
                        sent.drawn_lines);
                as_said = false;
            }
            CHECK(packet_received(t[0].s, &host, &news));
            const size_t runs = h == NUMBERED ? moves[e].numbered_runs : moves[e].news.runs;
            if (news.pages != moves[e].news.pages || news.runs != runs || news.lines != runs)
            {
                fprintf(stderr, "%s%s: units of %zu pages, %zu runs and %zu lines are new\n",
                        moves[e].name, headers[h], news.pages, news.runs, news.lines);
                as_said = false;
            }
        }
        packet_host_drop(&host);
        CHECK(as_said && close_three(t));
    }
    puts("PASS a page that moves keeps its paint under its new number, all but its number's");
    return true;
}

/* Both sessions edited alike, `from` for `to`, and published exact on their first page alone: how
 * many of the others wait. */
static bool first_page_edit(session t[2], const char *from, const char *to, size_t *waiting)
{
    for (size_t i = 0; i < 2; ++i)
    {
        size_t matched;
        CHECK(window_edit(&t[i], from, 0, strlen(from), to) &&
              window_prepare(&t[i], 1, 0, waiting, &matched));
    }
    return true;
}

/* A pending page is painted as it last was, but the packet has none of its lines, and the copies
 * of them are let go. Made whole, a text whose lines all moved takes the paint of each from the
 * last publication, and writes each line of the pages made once: fewer than 32 of an a5 page. */
static bool a_completion_takes_the_lines_before(void)
{
    char text[16384];
    size_t n = (size_t)snprintf(text, sizeof(text),
                                "\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                                "\\paginate(one){Few words.");
    for (size_t p = 0; p < 60; ++p)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "\n\n%zu. " PAGE_WORDS, p);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n");
    CHECK(n < sizeof(text));
    session t[2];
    CHECK(open_sessions(t, 2, text, n, true));
    litryn_serialization_profile sent = {0};
    litryn_stage_work work = {0};
    t[0].native.serialization = &sent;
    size_t waiting;
    size_t matched;
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(window_edit(&t[i], "Few words.", 0, 0, PAGE_WORDS PAGE_WORDS) &&
              window_prepare(&t[i], 1, 0, &waiting, &matched) && waiting > 4);
    }
    t[0].native.work = &work;
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(window_prepare(&t[i], 0, 0, &waiting, &matched) && !waiting);
    }
    /* Those of the paragraph typed in are drawn, and each page's own unit and its run's are made.
     */
    const size_t encoded = (size_t)work.stage[LITRYN_STAGE_SERIALIZATION].encoded;
    if (sent.painted_pages <= 4 || sent.drawn_lines >= 12 || encoded >= 32 * sent.painted_pages)
    {
        fprintf(stderr, "%zu of %zu pages painted, %zu lines drawn, %zu units made\n",
                sent.painted_pages, sent.pages, sent.drawn_lines, encoded);
    }
    CHECK(sent.painted_pages > 4 && sent.drawn_lines < 12 && encoded < 32 * sent.painted_pages);
    CHECK(equals_cold(t[0].s, &t[0].report) && close_sessions(t, 2));
    puts("PASS a publication made whole takes its lines from those before it");
    return true;
}

/* A page that waits and has never been painted shows its paper, which may be another one by the
 * next publication though the page still waits. */
static bool blank_pages_have_their_paper(void)
{
    static const char one[] = "\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                              "\\paginate(one){Few words.}\n";
    static const char many[] = "Few words.\n\n\\break(page)\n\nTwo.\n\n\\break(page)\n\nThree."
                               "\n\n\\break(page)\n\nFour.";
    session t[2];
    CHECK(open_sessions(t, 2, one, strlen(one), true));
    static const char *const edits[][2] = {{"Few words.", many}, {"size: a5", "size: a6"}};
    for (size_t e = 0; e < 2; ++e)
    {
        size_t waiting;
        CHECK(first_page_edit(t, edits[e][0], edits[e][1], &waiting));
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_live_snapshot snap;
            litryn_vector whole = {0};
            unsigned char states[8];
            const unsigned char *at[2];
            size_t length[2];
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
                  snapshot_whole(&snap, &whole));
            const size_t pages = sections_pages(&whole);
            CHECK(pages > 1 && pages <= sizeof(states) && page_states(&whole, pages, states) &&
                  states[0] == 1 && states[1] == 4);
            /* A paint opens with its paper, here the same for both pages. */
            CHECK(page_paint(&whole, 0, &at[0], &length[0]) &&
                  page_paint(&whole, 1, &at[1], &length[1]));
            const char *end = whole_find(&whole, (const char *)at[0], ">");
            const size_t opening = end ? (size_t)(end - (const char *)at[0]) : length[0];
            CHECK(opening < length[0] && opening < length[1] && !memcmp(at[0], at[1], opening));
            litryn_vector_destroy(&whole);
        }
    }
    CHECK(close_sessions(t, 2));
    puts("PASS a page never painted has the paper of its publication");
    return true;
}

/* What a page's paint defines, its clips, masks and gradients, it names by the page's number: a
 * page that moves is painted again to name them by its new one, and no page beside it is. The
 * gradient of a text's glyph run has no name, so a page with that alone keeps its paint. */
static bool moved_pages_name_what_they_define(void)
{
    static const struct
    {
        const char *drawn;
        bool in_runs;
    } pages[] = {
        {"\\group(x: 1in, y: 1in, width: 1in, height: 1in, clip: bounds){"
         "\\rectangle(width: 2in, height: 2in, fill: black)}",
         false},
        {"\\group(x: 1in, y: 1in, mask: fade){\\rectangle(width: 2in, height: 1in, fill: black)}",
         false},
        {"\\rectangle(x: 1in, y: 1in, width: 2in, height: 1in, "
         "fill: \\linear-gradient([black, white]))",
         false},
        {"\\rectangle(x: 1in, y: 1in, width: 2in, height: 1in, "
         "stroke: (paint: black, width: 2pt, position: inside))",
         false},
        {"\\frame(x: 1in, y: 1in, width: 3in, height: 1in){"
         "\\format(underline: (paint: \\linear-gradient([black, white]))){Shaded words.}}",
         false},
        {"\\frame(x: 1in, y: 1in, width: 3in, height: 1in){"
         "\\color(\\linear-gradient([black, white])){Shaded words.}}",
         true},
    };

    static const struct
    {
        const char *name, *from, *to;
        size_t written; /* The pages it writes on. */
        bool moves;
    } edits[] = {
        {"a page put in", "One ends.", "One ends.\n\n\\page(put, size: a5)", 1, true},
        {"a letter after it", "Two ends.", "Two xends.", 1, false},
        {"that page gone", "\\page(put, size: a5)", "", 0, true},
    };

    for (size_t k = 0; k < 2 * sizeof(pages) / sizeof(*pages); ++k)
    {
        const bool runs = k % 2;
        const size_t again = !pages[k / 2].in_runs; /* Painted for its new number. */
        char text[2048];
        const int n =
            snprintf(text, sizeof(text),
                     "\\document(font-family: \"Tinos\", font-size: 12pt, size: a5)\n"
                     "\\artwork(fade){\\rectangle(width: 2in, height: 1in, fill: black)}\n"
                     "\\paginate(one){One ends.\n\n\\break(page)\n\nTwo ends.}\n"
                     "\\page(art){%s}\n",
                     pages[k / 2].drawn);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        session t[3];
        CHECK(open_three(t, text, (size_t)n, runs));
        litryn_serialization_profile sent = {0};
        t[0].native.serialization = &sent;
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            CHECK(edit_all(t, 3, edits[e].from, edits[e].to, edits[e].name));
            CHECK(!runs || sent.painted_pages == edits[e].written + (edits[e].moves ? again : 0));
        }
        CHECK(close_three(t));
    }
    puts("PASS a page that moves names its clips, masks and gradients by its new number");
    return true;
}

static bool texts_have_their_own_pages(void)
{
    CHECK(texts_by_their_side());
    CHECK(texts_through_scattered_frames());
    CHECK(texts_on_one_page());
    CHECK(texts_whose_frames_change_places());
    CHECK(texts_round_what_stands_on_their_pages());
    CHECK(texts_with_a_page_written_in_them());
    CHECK(headers_by_what_they_show());
    CHECK(pages_with_their_own_headers());
    CHECK(a_text_without_pages());
    CHECK(texts_by_their_page());
    CHECK(moved_pages_keep_their_paint());
    CHECK(a_completion_takes_the_lines_before());
    CHECK(blank_pages_have_their_paper());
    CHECK(moved_pages_name_what_they_define());
    puts("PASS a text is composed on its own pages: pages elsewhere make none again, and its "
         "page's side, margins, objects and running heads are the publication's");
    return true;
}
#endif
