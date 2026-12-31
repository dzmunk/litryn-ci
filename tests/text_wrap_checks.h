#ifndef LITRYN_TEXT_WRAP_CHECKS_H
#define LITRYN_TEXT_WRAP_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits. */

/* Objects in text with a wrap (LANGUAGE "Text wrap"): a two-column frame on an A5 page, its columns
 * 2.125in wide from 0.75in and 3.125in, and an artwork 1.25in by 0.75in: each length exact in
 * layout units, so that a sum of them is where a page object writes it. */
#define WRAP_HEAD \
    "\\style(basic, font-family: \"Tinos\", font-size: 10pt, leading: 12pt, space-after: 0pt)\n" \
    "\\document(style: basic)\n" \
    "\\artwork(slab){\\rectangle(width: 1.25in, height: 0.75in, fill: (r: 200, g: 180, b: " \
    "150))}\n"
#define WRAP_PAGE(objects) \
    "\\page(p, size: a5){\\frame(text, x: 0.75in, y: 0.75in, width: 4.5in, height: 6.75in, " \
    "columns: 2, gutter: 0.25in)" objects "}\n"
#define WRAP_PARAGRAPH \
    "The harbour is sheltered by two breakwaters, the north one running out from the lighthouse " \
    "and the south one from the old customs house, and between their heads the fairway is buoyed " \
    "on both sides, red cans to port and green cones to starboard going in."
#define WRAP_STORY(object) \
    "\\story(s, through: [text]){" object WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH \
    "\n\n" WRAP_PARAGRAPH "}\n"

/* Each text cell's box and page, in order: what the text's lines are, whatever else the source
 * holds; of the pages from `first` on, numbered from it. */
static bool text_cells(litryn_editor_session *s, size_t first, litryn_vector *out)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction);
    litryn_native_edit_view v;
    CHECK(litryn_native_edit_get(snap.interaction, &v) == LITRYN_OK);
    CHECK(litryn_vector_init(out, litryn_allocator_system(), sizeof(litryn_i64),
                             _Alignof(litryn_i64)) == LITRYN_OK);
    for (size_t i = 0; i < v.count; ++i)
    {
        litryn_native_edit_cell c;
        CHECK(litryn_native_edit_read_cell(snap.interaction, i, &c) == LITRYN_OK);
        if (c.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || c.page < first)
        {
            continue;
        }
        const litryn_i64 box[5] = {c.left, c.top, c.right, c.bottom, (litryn_i64)(c.page - first)};
        CHECK(litryn_vector_append(out, box, 5) == LITRYN_OK);
    }
    CHECK(out->length);
    return true;
}

/* The text of `a` and `b`, each composed cold, stands alike (`same`) or not. */
static bool texts_compare(const char *a, const char *b, bool same, unsigned passes)
{
    session t[2];
    litryn_vector cells[2];
    const char *texts[2] = {a, b};
    for (size_t i = 0; i < 2; ++i)
    {
        /* Opened as session_open does, with the files the cold route reads. */
        t[i] = (session){0};
        t[i].native = session_native;
        t[i].policy = session_policy();
        t[i].policy.native = &t[i].native;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t[i].memory), 8,
                                                      &t[i].policy, texts[i], strlen(texts[i]),
                                                      NULL, 0, NULL, &t[i].s) == LITRYN_OK);
        for (size_t f = 0; f < cold_file_count; ++f)
        {
            CHECK(litryn_editor_session_library_supply(t[i].s, cold_files[f].path,
                                                       cold_files[f].bytes,
                                                       cold_files[f].length) == LITRYN_OK);
        }
        CHECK(session_trust(t[i].s, ++t[i].sequence));
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(text_cells(t[i].s, 0, &cells[i]));
        session_close(&t[i]);
    }
    CHECK(t[0].report.wrap_passes == passes);
    const bool equal = cells[0].length == cells[1].length &&
                       !memcmp(cells[0].data, cells[1].data, cells[0].length * sizeof(litryn_i64));
    if (equal != same)
        fprintf(stderr, "texts %s: %zu and %zu cells\n%s\n", same ? "differ" : "agree",
                cells[0].length, cells[1].length, a);
    CHECK(equal == same);
    litryn_vector_destroy(&cells[0]);
    litryn_vector_destroy(&cells[1]);
    return true;
}

/* The text of `texts[k]`, set without a problem, from page `first[k]` on. */
static bool texts_from(const char *const *texts, const size_t *first, size_t count,
                       litryn_vector *cells)
{
    for (size_t k = 0; k < count; ++k)
    {
        session t;
        CHECK(session_open(&t, texts[k], strlen(texts[k]), true, 0));
        litryn_editor_problem problem;
        CHECK(t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK &&
              !litryn_editor_session_problems_from(t.s, 0, &problem, 1));
        CHECK(text_cells(t.s, first[k], &cells[k]));
        session_close(&t);
    }
    return true;
}

static bool cells_alike(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && !memcmp(a->data, b->data, a->length * sizeof(litryn_i64));
}

/* The scopes the objects of the session's text are painted in, in order: each one's name and where
 * it stands. */
static bool objects_painted(session *t, litryn_vector *out)
{
    static const char opens[] = "data-object=\"";
    litryn_live_snapshot snap;
    litryn_vector whole;
    CHECK(litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
          snapshot_whole(&snap, &whole));
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const char *const bytes = whole.data;
    for (size_t i = 0; i + sizeof(opens) <= whole.length; ++i)
    {
        if (!memcmp(bytes + i, opens, sizeof(opens) - 1))
        {
            const char *const end = memchr(bytes + i, '>', whole.length - i);
            CHECK(end &&
                  litryn_vector_append(out, bytes + i, (size_t)(end - bytes) - i) == LITRYN_OK);
        }
    }
    litryn_vector_destroy(&whole);
    CHECK(out->length);
    return true;
}

static bool painted_alike(const litryn_vector *a, const litryn_vector *b)
{
    const bool alike = a->length == b->length && !memcmp(a->data, b->data, a->length);
    if (!alike)
        fprintf(stderr, "painted %.*s\nand %.*s\n", (int)a->length, (const char *)a->data,
                (int)b->length, (const char *)b->data);
    return alike;
}

/* A \\paginate of two columns 52mm wide and 100mm high. */
#define WRAP_PAGES "\\paginate(main, width: 130mm, height: 120mm, margin: 10mm, columns: 2){"

/* The text goes around an object written in it on a page past the first as it does on the first:
 * after a page break it stands from there on as it does at its text's start, whatever the object's
 * anchor, and not as without the object. A break written between an object and the text it stands
 * by takes the object along. */
static bool wraps_on_later_pages(void)
{
    static const char *const objects[] = {
        "\\slab(anchor: free, x: 8mm, y: 12mm, wrap: bounds)\n",
        "\\slab(anchor: above, align: center, wrap: bounds)\n",
        "\\slab(anchor: top, align: end, wrap: bounds)\n",
        "\\slab(anchor: bottom, align: start, wrap: jump)\n",
    };
    static char at_start[4096], broken[4096], between[4096], without[4096];
    for (size_t k = 0; k < sizeof(objects) / sizeof(*objects); ++k)
    {
        static const char text[] = WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "}\n";
        static const char front[] = WRAP_HEAD WRAP_PAGES WRAP_PARAGRAPH "\n\n";
        snprintf(at_start, sizeof(at_start), "%s%s%s", WRAP_HEAD WRAP_PAGES, objects[k], text);
        snprintf(broken, sizeof(broken), "%s\\break(page)\n%s%s", front, objects[k], text);
        snprintf(between, sizeof(between), "%s%s\\break(page)\n%s", front, objects[k], text);
        snprintf(without, sizeof(without), "%s\\break(page)\n%s", front, text);
        const char *texts[4] = {at_start, broken, between, without};
        static const size_t first[4] = {0, 1, 1, 1};
        litryn_vector cells[4];
        CHECK(texts_from(texts, first, 4, cells));
        CHECK(cells_alike(&cells[0], &cells[1]) && cells_alike(&cells[0], &cells[2]));
        CHECK(!cells_alike(&cells[0], &cells[3]));
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_vector_destroy(&cells[i]);
        }
    }
    puts("PASS an object with a wrap on a later page, the text around it as on the first");
    return true;
}

/* An object with a wrap goes with the text it stands by, and a heading before it with both: at
 * each place down two columns the heading and the text's first line stand in one column. Written
 * last in a text with footnotes, in a footnote or in a table's cell, it has no text to stand by and
 * takes its own room, as with no wrap. A cell in a footnote, set there as the note's paragraphs, is
 * no other: a free object last in one stands where it does before an empty paragraph. */
static bool wrapped_objects_go_with_their_text(void)
{
    static const char heading[] = "\\heading{Harbour}\n\n";
    static const char *const objects[] = {"\\slab(anchor: free, x: 20mm, y: 6mm, wrap: bounds)\n",
                                          "\\slab(anchor: above, align: end, wrap: bounds)\n"};
    static char text[8192];
    for (size_t lines = 0; lines < 48; ++lines)
    {
        size_t n = (size_t)snprintf(text, sizeof(text), "%s", WRAP_HEAD WRAP_PAGES);
        for (size_t i = 0; i < lines; ++i)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "Line.\n\n");
        }
        snprintf(text + n, sizeof(text) - n, "%s%s%s}\n", heading, objects[lines % 2],
                 WRAP_PARAGRAPH);
        const char *texts[1] = {text};
        static const size_t first[1] = {0};
        litryn_vector cells;
        CHECK(texts_from(texts, first, 1, &cells));
        const litryn_i64 *title = (const litryn_i64 *)cells.data + lines * strlen("Line.") * 5;
        const litryn_i64 *body = title + strlen("Harbour") * 5;
        const litryn_i64 middle = (litryn_i64)65 * 4294967296 * 10 / 254;
        CHECK(title[4] == body[4] && (title[0] < middle) == (body[0] < middle) &&
              title[1] < body[1]);
        litryn_vector_destroy(&cells);
    }
    static const char *const last[][2] = {
        {WRAP_HEAD WRAP_PAGES "A line\\footnote{Its note.} with a note.\n\n"
                              "\\slab(anchor: above, align: start, wrap: bounds)}\n",
         WRAP_HEAD WRAP_PAGES "A line\\footnote{Its note.} with a note.\n\n"
                              "\\slab(anchor: above, align: start)}\n"},
        {WRAP_HEAD WRAP_PAGES
         "A line\\footnote{Its note.\n\n\\slab(anchor: above, align: start, wrap: bounds)} with "
         "a note\\footnote{Another.}.}\n",
         WRAP_HEAD WRAP_PAGES "A line\\footnote{Its note.\n\n\\slab(anchor: above, align: start)} "
                              "with a note\\footnote{Another.}.}\n"},
        {WRAP_HEAD WRAP_PAGES
         "\\table{\n\\row{One | \\cell{Two\n\n"
         "\\slab(anchor: above, align: start, wrap: bounds)}}\n}\n\nA line.}\n",
         WRAP_HEAD WRAP_PAGES "\\table{\n\\row{One | \\cell{Two\n\n"
                              "\\slab(anchor: above, align: start)}}\n}\n\nA line.}\n"},
#define NOTED_TABLE(object) \
    WRAP_HEAD WRAP_PAGES "A line\\footnote{Its note.\n\n\\table{\n\\row{\\cell{One\n\n" object \
                         "} | Two}\n\\row{Three | Four}\n}}.}\n"
        {NOTED_TABLE("\\slab(anchor: above, align: start, wrap: bounds)"),
         NOTED_TABLE("\\slab(anchor: above, align: start)")},
        {NOTED_TABLE("\\slab(anchor: free, x: 4mm)"),
         NOTED_TABLE("\\slab(anchor: free, x: 4mm)\n\n\\blankline")},
#undef NOTED_TABLE
    };
    for (size_t k = 0; k < sizeof(last) / sizeof(*last); ++k)
    {
        litryn_vector cells[2];
        litryn_vector painted[2];
        for (size_t i = 0; i < 2; ++i)
        {
            session t;
            CHECK(session_open(&t, last[k][i], strlen(last[k][i]), true, 0));
            CHECK(t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
            CHECK(text_cells(t.s, 0, &cells[i]) && objects_painted(&t, &painted[i]));
            session_close(&t);
        }
        CHECK(cells_alike(&cells[0], &cells[1]) && painted_alike(&painted[0], &painted[1]));
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_vector_destroy(&cells[i]);
            litryn_vector_destroy(&painted[i]);
        }
    }
    puts("PASS an object with a wrap goes with the text after it, under a heading at any place in "
         "a column, and takes its own room last in a text, a footnote or a cell");
    return true;
}

/* An object that takes no room stands on the line of text after it and goes where that line goes:
 * past the break every paragraph of its block has, across the columns its paragraph or its table
 * spans, under its cell's inset. Put before a block or at its start, on a line of its own or not,
 * and taken out again, it moves no line of the text and is no problem. */
static bool objects_go_where_their_line_does(void)
{
    static const char *const blocks[][2] = {
        {"\\block(break-before: page){", "The next page.\n\nAnd the one after it.}"},
        {"\\block(break-before: column, space-before: 12pt){", "The next column.}"},
        {"\\block(span: all){", "Across both columns.}"},
        {"\\block(span: all, break-before: page, space-before: 12pt){", "Across the next page.}"},
        {"\\block(split: 2){", "In two lanes, the first and then the second beside it.}"},
        {"\\table(span: all){\n\\row{", "One | Two}\n\\row{Three | Four}\n}"},
        {"\\table{\n\\row{\\cell(inset: 6pt){", "One\n\nmore} | Two}\n}"},
        {"\\list(break-before: page){\n\\item{", "An item.}\n\\item{Another.}\n}"},
    };
#define FREE_SLAB "\\slab(anchor: free, x: 4mm, y: 6mm)"
    static const char *const objects[] = {FREE_SLAB, FREE_SLAB "\n", FREE_SLAB "\n" FREE_SLAB "\n"};
#undef FREE_SLAB
    for (size_t k = 0; k < sizeof(blocks) / sizeof(*blocks) * 2; ++k)
    {
        const char *const *block = blocks[k / 2];
        char text[2048];
        snprintf(text, sizeof(text), "%sA line.\n\n%s%s\n\nThe last line.}\n", WRAP_HEAD WRAP_PAGES,
                 block[0], block[1]);
        const size_t at =
            sizeof(WRAP_HEAD WRAP_PAGES "A line.\n\n") - 1 + (k % 2 ? strlen(block[0]) : 0);
        session t;
        CHECK(session_open(&t, text, strlen(text), true, 0));
        litryn_editor_problem problem;
        litryn_vector plain;
        CHECK(!litryn_editor_session_problems_from(t.s, 0, &problem, 1) &&
              text_cells(t.s, 0, &plain));
        for (size_t i = 0; i < sizeof(objects) / sizeof(*objects) * 2; ++i)
        {
            const char *const object = objects[i / 2];
            CHECK(i % 2 ? session_edit(&t, at, at + strlen(object), "")
                        : session_edit(&t, at, at, object));
            litryn_vector cells;
            CHECK(proof_equals_cold(t.s, &t.report) && text_cells(t.s, 0, &cells));
            if (!cells_alike(&plain, &cells) ||
                litryn_editor_session_problems_from(t.s, 0, &problem, 1))
            {
                fprintf(stderr, "block %zu, object %zu %s\n", k, i / 2, i % 2 ? "out" : "in");
                CHECK(false);
            }
            litryn_vector_destroy(&cells);
        }
        litryn_vector_destroy(&plain);
        session_close(&t);
    }
    puts(
        "PASS an object that takes no room goes with the line it stands on: past its break, across "
        "its span and under its cell's inset");
    return true;
}

/* A table's cell is a text of its own: an object that takes no room, written last in one, stands by
 * a line of its own there whatever follows the table: where it stands before an empty paragraph,
 * the cell as high as with that paragraph alone. A margin note there is a problem, as last in any
 * text. */
static bool objects_end_a_cell(void)
{
    static const struct
    {
        const char *before, *empty, *after;
    } cells[] = {
        {"\\table{\n\\row{One | ", "", "}\n}"},
        {"\\table{\n\\row{", "", " | Two}\n\\row{Three | Four}\n}"},
        {"\\table{\n\\row{One | \\cell{Two\n\n", "\\blankline", "}}\n}"},
        {"\\table{\n\\row{\\cell{One\n\n", "\\blankline", "} | Two}\n\\row{Three | Four}\n}"},
        {"\\table{\n\\row{\\cell(span: 2){One\n\n", "\\blankline",
         "} | Two}\n\\row{Three | Four | Five}\n}"},
        {"\\table{\n\\row{One | \\cell(row-span: 2){Two\n\n", "\\blankline",
         "}}\n\\row{Three}\n\\row{Four | Five}\n}"},
        {"\\table{\n\\row{One | \\cell(rotation: 90deg){Two\n\n", "\\blankline", "}}\n}"},
        {"\\table{\n\\row{One | \\cell{Two\n\n\\slab(anchor: free)\n", "", "}}\n}"},
        {"\\table(header-rows: 1){\n\\row{One | ", "", "}\n\\row{Three | Four}\n}"},
        {"\\table{\n\\row{One | \\cell{\\list{\n\\item{", "", "}\n}}}\n}"},
    };

    static const struct
    {
        const char *written;
        size_t problem;
    } objects[] = {
        {"\\slab(anchor: free, x: 4mm, y: 6mm)", 0},
        {"\\rectangle(anchor: outside, width: 2mm, height: 2mm)", 3107},
    };

    for (size_t k = 0; k < sizeof(cells) / sizeof(*cells); ++k)
    {
        char text[2048];
        const size_t at = (size_t)snprintf(text, sizeof(text), "%sA line.\n\n%s",
                                           WRAP_HEAD WRAP_PAGES, cells[k].before);
        snprintf(text + at, sizeof(text) - at, "%s%s\n\nThe last line.}\n", cells[k].empty,
                 cells[k].after);
        session t;
        CHECK(session_open(&t, text, strlen(text), true, 0));
        litryn_editor_problem problem;
        litryn_vector plain;
        CHECK(!litryn_editor_session_problems_from(t.s, 0, &problem, 1) &&
              text_cells(t.s, 0, &plain));
        const char *stands = cells[k].empty;
        for (size_t i = 0; i <= sizeof(objects) / sizeof(*objects); ++i)
        {
            const bool object = i < sizeof(objects) / sizeof(*objects);
            const char *const next = object ? objects[i].written : cells[k].empty;
            const size_t listed = object ? objects[i].problem : 0;
            CHECK(session_edit(&t, at, at + strlen(stands), next));
            stands = next;
            litryn_vector with;
            CHECK((listed || proof_equals_cold(t.s, &t.report)) && text_cells(t.s, 0, &with));
            problem.code = 0;
            litryn_editor_session_problems_from(t.s, 0, &problem, 1);
            if (!cells_alike(&plain, &with) || problem.code != listed)
            {
                fprintf(stderr, "cell %zu: %s\n", k, next);
                CHECK(false);
            }
            litryn_vector_destroy(&with);
            if (object)
            {
                /* Its line is the empty paragraph's, with one written after it. */
                const char *const after = *cells[k].empty ? "\n\n\\blankline" : "\\blankline";
                const size_t end = at + strlen(next);
                litryn_vector own;
                litryn_vector before;
                CHECK(objects_painted(&t, &own) && session_edit(&t, end, end, after));
                CHECK(objects_painted(&t, &before) && painted_alike(&own, &before));
                CHECK(session_edit(&t, end, end + strlen(after), ""));
                litryn_vector_destroy(&own);
                litryn_vector_destroy(&before);
            }
        }
        litryn_vector_destroy(&plain);
        session_close(&t);
    }
    puts("PASS an object that takes no room, last in a table's cell, stands by its own line there");
    return true;
}

/* A warning of `kind` at the source bytes `at`. */
static bool warned_at(session *t, unsigned kind, const char *at)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->s, &length);
    const litryn_vector *list = NULL;
    CHECK(litryn_live_problems(t->s->live, &list) == LITRYN_OK);
    const litryn_document_problem *all = list->data;
    for (size_t i = 0; i < list->length; ++i)
    {
        if (all[i].code == LITRYN_PUBLISHING_WARNING_BASE + kind &&
            all[i].origin.length == strlen(at) &&
            all[i].origin.start + all[i].origin.length <= length &&
            !memcmp(bytes + all[i].origin.start, at, strlen(at)))
        {
            return true;
        }
    }
    return false;
}

/* An object in text anchored off its line with a wrap takes no room, and the text goes around its
 * box as around a page object's at the same box, composed once: `bounds` at its column's top,
 * `jump`, `wrap-side` at the column's end, at its foot, over two columns, an image, one below a
 * jump and one whose own jump sends its anchor line to the next column, or to the next page, and
 * which keeps its place. */
static bool anchored_wraps(void)
{
    static const struct
    {
        const char *in_text, *on_page;
    } cases[] = {
        {"\\slab(anchor: top, align: start, wrap: bounds, wrap-gap: 2mm)\n\n",
         "\\slab(x: 0.75in, y: 0.75in, wrap: bounds, wrap-gap: 2mm)"},
        {"\\slab(anchor: top, align: start, wrap: jump)\n\n",
         "\\slab(x: 0.75in, y: 0.75in, wrap: jump)"},
        {"\\slab(anchor: top, align: end, wrap: bounds, wrap-side: left)\n\n",
         "\\slab(x: 1.625in, y: 0.75in, wrap: bounds, wrap-side: left)"},
        {"\\slab(anchor: bottom, align: start, wrap: bounds, wrap-gap: 2mm)\n\n",
         "\\slab(x: 0.75in, y: 6.75in, wrap: bounds, wrap-gap: 2mm)"},
        {"\\slab(anchor: free, x: 1.5in, y: 0.5in, wrap: bounds)\n\n",
         "\\slab(x: 2.25in, y: 1.25in, wrap: bounds)"},
    };

    /* Six paragraphs: past the first column's foot. */
    static const char words[] =
        WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH
                       "\n\n" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "}\n";
    static char a[8192], b[8192], plain[8192];
    snprintf(plain, sizeof(plain), "%s%s", WRAP_HEAD WRAP_PAGE("") "\\story(s, through: [text]){",
             words);
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        snprintf(a, sizeof(a), "%s%s%s", WRAP_HEAD WRAP_PAGE("") "\\story(s, through: [text]){",
                 cases[k].in_text, words);
        snprintf(b, sizeof(b), WRAP_HEAD WRAP_PAGE("%s") "\\story(s, through: [text]){%s",
                 cases[k].on_page, words);
        CHECK(texts_compare(a, b, true, 1));
        CHECK(texts_compare(a, plain, false, 1));
    }
    /* A table in a footnote is set as plain paragraphs of the note: the text beside it goes around
     * the object as it does without a table. */
    static const char noted[] =
        "Short words\\footnote{Its note.\n\n\\table{\n\\row{a | b}\n\\row{c | "
        "d}\n}\n\nMore.}.\n\n" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "}\n";
    snprintf(a, sizeof(a), "%s%s%s", WRAP_HEAD WRAP_PAGE("") "\\story(s, through: [text]){",
             cases[0].in_text, noted);
    snprintf(b, sizeof(b), WRAP_HEAD WRAP_PAGE("%s") "\\story(s, through: [text]){%s",
             cases[0].on_page, noted);
    CHECK(texts_compare(a, b, true, 1));
    /* An image, its natural proportion scaled to the width it writes. */
    static unsigned char star[65536];
    size_t star_length = 0;
    CHECK(read_file("examples/resources/star.png", star, sizeof(star), &star_length));
    cold_files[0] = (cold_file){"images/star.png", star, star_length};
    cold_file_count = 1;
    static const char image_in_text[] = WRAP_HEAD WRAP_PAGE("")
        WRAP_STORY("\\image(\"images/star.png\", width: 20mm, anchor: top, align: start, "
                   "wrap: bounds, wrap-gap: 1mm)\n\n");
    static const char image_on_page[] =
        WRAP_HEAD WRAP_PAGE("\\image(\"images/star.png\", x: 0.75in, y: 0.75in, width: 20mm, "
                            "wrap: bounds, wrap-gap: 1mm)") WRAP_STORY("");
    CHECK(texts_compare(image_in_text, image_on_page, true, 1));
    cold_file_count = 0;
    /* The object `above` stands under the line that the jump set below it: a hundredth higher than
     * here, beside the same lines. */
    static const char below[] = WRAP_HEAD WRAP_PAGE(
        "") "\\story(s, through: [text]){"
            "\\slab(anchor: top, align: start, wrap: jump)\n\nShort words.\n\n"
            "\\slab(anchor: above, align: start, wrap: bounds)\n\n" WRAP_PARAGRAPH "}\n";
    static const char below_on_page[] = WRAP_HEAD WRAP_PAGE(
        "\\slab(x: 0.75in, y: 0.75in, wrap: jump)\\slab(x: 0.75in, y: 1.68in, wrap: "
        "bounds)") "\\story(s, through: [text]){Short words.\n\n" WRAP_PARAGRAPH "}\n";
    CHECK(texts_compare(below, below_on_page, true, 1));
    /* Two `above` one line: the second under the first where it would cover it, its gap kept, else
     * beside it. */
#define ABOVE_TWICE(first, second) \
    WRAP_HEAD WRAP_PAGE("") "\\story(s, through: [text]){" first "\n\n" second \
                            "\n\n" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "}\n"
#define PAGE_TWICE(first, second) \
    WRAP_HEAD WRAP_PAGE(first second) "\\story(s, through: [text]){" WRAP_PARAGRAPH \
                                      "\n\n" WRAP_PARAGRAPH "}\n"
#define SQUARE(options) "\\rectangle(width: 0.5in, height: 0.5in, fill: black, " options ")"
    static const char *const twice[][2] = {
        {ABOVE_TWICE("\\slab(anchor: above, align: start, wrap: jump)",
                     "\\slab(anchor: above, align: start, wrap: bounds)"),
         PAGE_TWICE("\\slab(x: 0.75in, y: 0.75in, wrap: jump)",
                    "\\slab(x: 0.75in, y: 1.5in, wrap: bounds)")},
        {ABOVE_TWICE("\\slab(anchor: above, align: start, wrap: bounds, "
                     "wrap-gap: (bottom: 0.25in))",
                     "\\slab(anchor: above, align: end, wrap: bounds)"),
         PAGE_TWICE("\\slab(x: 0.75in, y: 0.75in, wrap: bounds, wrap-gap: (bottom: 0.25in))",
                    "\\slab(x: 1.625in, y: 1.75in, wrap: bounds)")},
        {ABOVE_TWICE(SQUARE("anchor: above, align: start, wrap: bounds"),
                     SQUARE("anchor: above, align: end, wrap: bounds")),
         PAGE_TWICE(SQUARE("x: 0.75in, y: 0.75in, wrap: bounds"),
                    SQUARE("x: 2.375in, y: 0.75in, wrap: bounds"))},
    };
#undef ABOVE_TWICE
#undef PAGE_TWICE
#undef SQUARE
    for (size_t k = 0; k < sizeof(twice) / sizeof(*twice); ++k)
        CHECK(texts_compare(twice[k][0], twice[k][1], true, 1));

    /* One-line paragraphs fill the column past the jump's height below the object's anchor line. */
    static const struct
    {
        const char *in_text, *on_page;
        unsigned line;
    } leaves[] = {
        {WRAP_HEAD WRAP_PAGE("") "\\story(s, through: [text]){",
         WRAP_HEAD WRAP_PAGE(
             "\\slab(x: 0.75in, y: 0.75in, wrap: jump)") "\\story(s, through: [text]){",
         38},
        {WRAP_HEAD "\\paginate(main, width: 5in, height: 4.75in, margin: 0.5in){",
         WRAP_HEAD "\\artwork(first-slab){\\rectangle(x: 0.5in, y: 0.5in, width: 1.25in, "
                   "height: 0.75in)}\n"
                   "\\paginate(main, width: 5in, height: 4.75in, margin: 0.5in, "
                   "decorations: (first: [\\first-slab(wrap: jump)])){",
         21},
    };

    for (size_t k = 0; k < sizeof(leaves) / sizeof(*leaves); ++k)
    {
        char *texts[2] = {a, b};
        for (size_t i = 0; i < 2; ++i)
        {
            size_t n = (size_t)snprintf(texts[i], sizeof(a), "%s",
                                        i ? leaves[k].on_page : leaves[k].in_text);
            for (unsigned line = 1; line < 60; ++line)
            {
                const char *object = i || line != leaves[k].line
                                         ? ""
                                         : "\\slab(anchor: top, align: start, wrap: jump)\n\n";
                n += (size_t)snprintf(texts[i] + n, sizeof(a) - n, "%sLine %u.%s", object, line,
                                      line + 1 < 60 ? "\n\n" : "}\n");
            }
        }
        CHECK(texts_compare(a, b, true, 1));
    }
    puts("PASS objects in text with a wrap, composed once: as a page object at their box (bounds, "
         "jump, a side, a foot, two columns, an image, one below another, two over one line, one "
         "its "
         "own jump leaves)");
    return true;
}

/* The objects as the editor reads them: the page of each, in order, and whether it stands in a
 * line of its text. */
static bool objects_read(session *t, const long long *pages, const bool *in_line, size_t count)
{
    litryn_vector json;
    CHECK(litryn_editor_session_text_objects(t->s, t->report.revision, 1u << 20, &json) ==
          LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *at = json.data;
    size_t found = 0;
    for (; (at = strstr(at, "\"page\":")) != NULL; ++found)
    {
        at += strlen("\"page\":");
        CHECK(found < count && strtoll(at, NULL, 10) == pages[found]);
        CHECK((at = strstr(at, "\"inLine\":")) != NULL);
        CHECK(!strncmp(at + strlen("\"inLine\":"), "true", 4) == in_line[found]);
    }
    litryn_vector_destroy(&json);
    CHECK(found == count);
    return true;
}

/* An object whose own jump sends its line to the next page is read on the page it stands on,
 * whether it is written on lines of its own or in its line; edited, kept and verified, it is the
 * cold composition while its line goes on and comes back. */
static bool objects_past_their_line(void)
{
    static const struct
    {
        unsigned line;
        bool in_line;
        const char *call;
    } cases[] = {
        {21, false, "\\slab(anchor: top, align: start, wrap: jump)"},
        {22, false, "\\slab(anchor: free, x: 1in, y: -1in, wrap: jump)"},
        {22, true, "\\slab(anchor: free, x: 1in, y: -1in, wrap: jump)"},
    };

    static char text[4096];
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        size_t n = (size_t)snprintf(text, sizeof(text), "%s",
                                    WRAP_HEAD
                                    "\\paginate(main, width: 5in, height: 4.75in, margin: 0.5in){");
        for (unsigned line = 1; line < 30; ++line)
        {
            const bool here = line == cases[k].line;
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%sLine %s%u.%s",
                                  here && !cases[k].in_line ? cases[k].call : "",
                                  here && !cases[k].in_line ? "\n\n" : "",
                                  here && cases[k].in_line ? cases[k].call : "", line,
                                  line + 1 < 30 ? "\n\n" : "}\n");
        }
        session t;
        CHECK(session_open(&t, text, n, true, 0));
        CHECK(t.report.wrap_passes == 1 && equals_cold(t.s, &t.report));
        static const long long first[1] = {0};
        CHECK(objects_read(&t, first, &cases[k].in_line, 1));
        /* Lines taken out before it, and it stands by its text again, on the first page still. */
        const size_t from = offset_of(t.s, "Line 2.");
        const size_t until = offset_of(t.s, "Line 8.");
        CHECK(from != SIZE_MAX && until != SIZE_MAX && session_edit(&t, from, until, ""));
        CHECK(equals_cold(t.s, &t.report) && objects_read(&t, first, &cases[k].in_line, 1));
        session_close(&t);
        const pair_edit edits[] = {{"Line 2.", "Line one more.\n\n", false},
                                   {"Line one more.\n\n", "Line one more.\n\n", true},
                                   {"wrap: jump", "wrap-gap: 3mm, ", false},
                                   {"Line 25.", "More. ", false}};
        CHECK(pair_equal(text, n, edits, sizeof(edits) / sizeof(*edits)));
    }
    puts("PASS an object whose own jump sends its line to the next page is read on the page it "
         "stands on, edited, kept and verified as cold");
    return true;
}

/* Two texts side by side, 1.625in wide with 0.25in between, the second starting 0.5in lower. */
#define WRAP_PAIR(objects) \
    "\\page(p, size: a5){\\frame(left, x: 0.75in, y: 0.75in, width: 1.625in, height: 6.5in)" \
    "\\frame(right, x: 2.625in, y: 1.25in, width: 1.625in, height: 5.5in)" objects "}\n"

/* An object whose wrap reaches another text's column stands where its own text stood it, and both
 * texts are composed again beside it: in two compositions, as beside a page object at its box. Five
 * texts, each object reaching the next text only once the one before has pushed it down, are left
 * at the fourth with warning 4061 at the wrap still found, alike every time. Each, edited, kept and
 * verified, is the cold composition; every allocation failure of a settling composition leaves the
 * session as it was. */
static bool wraps_between_texts(void)
{
#define PAIRED(on_page, in_text) \
    WRAP_HEAD WRAP_PAIR( \
        on_page) "\\story(a, through: [left]){Short words.\n\n" in_text WRAP_PARAGRAPH \
                 "\n\n" WRAP_PARAGRAPH "}\n\\story(b, through: [right]){" WRAP_PARAGRAPH \
                 "\n\n" WRAP_PARAGRAPH "}\n"
    static const char paired[] =
        PAIRED("", "\\slab(anchor: above, align: start, x: 1.25in, y: 0.7in, wrap: bounds)\n\n");
    /* A hundredth lower than there, beside the same lines. */
    static const char on_page[] = PAIRED("\\slab(x: 2in, y: 1.63in, wrap: bounds)", "");
#undef PAIRED
    CHECK(texts_compare(paired, on_page, true, 2));
    /* One with no room left in its column goes on with its text, which stays there with it. */
#define MOVED(on_page, in_text) \
    WRAP_HEAD "\\page(p, size: a5){\\frame(one, x: 0.75in, y: 0.75in, width: 1.625in, " \
              "height: 1.5in)\\frame(two, x: 0.75in, y: 3in, width: 1.625in, height: 4in)" \
              "\\frame(right, x: 2.625in, y: 0.75in, width: 1.625in, height: 6.5in)" on_page \
              "}\n\\story(a, through: [one, two]){One.\n\nTwo.\n\nThree.\n\nFour.\n\nFive.\n\n" \
              "Six.\n\n" in_text WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH \
              "}\n\\story(b, through: [right]){" WRAP_PARAGRAPH "\n\n" WRAP_PARAGRAPH "}\n"
    static const char moved[] =
        MOVED("", "\\slab(anchor: above, align: start, x: 1.25in, wrap: bounds)\n\n");
    static const char moved_on_page[] =
        MOVED("\\slab(x: 2in, y: 3in, wrap: bounds)", "\\break(column)\n");
#undef MOVED
    CHECK(texts_compare(moved, moved_on_page, true, 2));
    session t;
    CHECK(session_open(&t, paired, sizeof(paired) - 1, true, 0));
    CHECK(t.report.wrap_passes == 2 && equals_cold(t.s, &t.report));
    CHECK(!warned_at(&t, LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, "bounds"));
    size_t at = offset_of(t.s, "Short words.");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at, "A few more "));
    /* Drawn back over its own text it reaches the other no more, and then again. */
    at = offset_of(t.s, "x: 1.25in, y: 0.7in, wrap");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen("x: 1.25in"), "x: 0in"));
    CHECK(t.report.wrap_passes == 1);
    CHECK(session_edit(&t, at, at + strlen("x: 0in"), "x: 1.5in") && t.report.wrap_passes == 2);
    at = offset_of(t.s, "wrap: bounds");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen("wrap: bounds"), "wrap: none"));
    CHECK(t.report.wrap_passes == 1);
    session_close(&t);
    /* Five texts down a staircase, 40mm a step: with one line before its object a text's reaches
     * 39.4mm below its first line's top, with two 43.7mm. */
    static char stairs[8192];
    size_t n = (size_t)snprintf(stairs, sizeof(stairs), "%s",
                                WRAP_HEAD "\\page(p, width: 260mm, height: 300mm){");
    for (unsigned k = 0; k < 5; ++k)
    {
        n += (size_t)snprintf(stairs + n, sizeof(stairs) - n,
                              "\\frame(f%u, x: %umm, y: %umm, width: 40mm, height: 100mm)", k,
                              10 + 46 * k, 20 + 40 * k);
    }
    n += (size_t)snprintf(stairs + n, sizeof(stairs) - n, "}\n");
    for (unsigned k = 0; k < 5; ++k)
    {
        n += (size_t)snprintf(
            stairs + n, sizeof(stairs) - n, "\\story(s%u, through: [f%u]){%sText.\n\n%sLine %u.}\n",
            k, k, k ? "" : "First.\n\n",
            k < 4 ? "\\slab(anchor: above, align: end, wrap: jump, wrap-gap: 8mm)\n\n" : "", k);
    }
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(session_open(&t, stairs, n, true, 0));
        CHECK(t.report.status == LITRYN_OK &&
              t.report.wrap_passes == LITRYN_PUBLISHING_WRAP_PASSES);
        CHECK(warned_at(&t, LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, "jump"));
        CHECK(equals_cold(t.s, &t.report));
        litryn_live_snapshot snap;
        CHECK(litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole[i]));
        if (i == 1)
        {
            /* Edited and back, each composed again from no wraps as the cold route is. */
            at = offset_of(t.s, "First.");
            CHECK(at != SIZE_MAX && session_edit(&t, at + 5, at + 6, "!"));
            CHECK(warned_at(&t, LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, "jump"));
            CHECK(session_edit(&t, at + 5, at + 6, "."));
            /* The texts kept, further on in the file. */
            at = offset_of(t.s, "\\story(s0");
            CHECK(at != SIZE_MAX && session_edit(&t, at, at, "\n\n"));
            CHECK(warned_at(&t, LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, "jump"));
        }
        session_close(&t);
    }
    CHECK(whole[0].length == whole[1].length &&
          !memcmp(whole[0].data, whole[1].data, whole[0].length));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    /* Kept and verified alike. */
    static const pair_edit edits[] = {{"Short words.", "A few more ", false},
                                      {"wrap: bounds)", "wrap-gap: 3mm, ", false},
                                      {"wrap-gap: 3mm, ", "wrap-gap: 3mm, ", true}};
    CHECK(pair_equal(paired, sizeof(paired) - 1, edits, sizeof(edits) / sizeof(*edits)));
    /* Allocation failures through the settling compositions, sampled across them. */
    CHECK(session_open(&t, paired, sizeof(paired) - 1, true, 0));
    const size_t opened = t.memory.attempts;
    at = offset_of(t.s, "Short words.");
    const litryn_editor_source_change change = {at, at, "More ", 5};
    litryn_editor_command command = {.sequence = ++t.sequence,
                                     .revision = t.report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    /* As many as opening it made, the session's own and one settling preparation's. */
    const size_t attempts = opened;
    const size_t step = attempts / 200 ? attempts / 200 : 1;
    size_t failed = 0;
    for (size_t site = 0;; site += step)
    {
        t.memory.fail_on_attempt = t.memory.attempts + 1 + site;
        const size_t started = t.memory.attempts;
        litryn_live_report report;
        const litryn_result r = litryn_editor_session_prepare(t.s, &report);
        const bool reached = t.memory.attempts >= started + 1 + site;
        t.memory.fail_on_attempt = 0;
        CHECK(!t.memory.metadata_error);
        if (!reached)
        {
            CHECK(r == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            break;
        }
        ++failed;
        CHECK(failed < 100000);
    }
    CHECK(failed > 20);
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY);
    CHECK(equals_cold(t.s, &t.report));
    session_close(&t);
    CHECK(!t.memory.live_count && !t.memory.metadata_error);
    printf("PASS objects in text whose wrap reaches another text: settled in two compositions, as "
           "a page object at their box, unsettled at four warned alike, kept and verified, %zu "
           "allocation failures; equal to cold\n",
           failed);
    return true;
}

#endif
