#ifndef LITRYN_TEXT_WRAP_CHECKS_H
#define LITRYN_TEXT_WRAP_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits. */

/* Objects in text with a wrap (LANGUAGE "Text wrap"): a two-column frame on an A5 page, its first
 * column 53mm wide from 18mm, and an artwork 30mm by 20mm. */
#define WRAP_HEAD \
    "\\style(basic, font-family: \"Tinos\", font-size: 10pt, leading: 12pt, space-after: 0pt)\n" \
    "\\document(style: basic)\n" \
    "\\artwork(slab){\\rectangle(width: 30mm, height: 20mm, fill: (r: 200, g: 180, b: 150))}\n"
#define WRAP_PAGE(objects) \
    "\\page(p, size: a5){\\frame(text, x: 18mm, y: 18mm, width: 112mm, height: 174mm, columns: " \
    "2, " \
    "gutter: 6mm)" objects "}\n"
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
              !litryn_editor_session_problems_from(t.s, &t.report, 0, &problem, 1));
        CHECK(text_cells(t.s, first[k], &cells[k]));
        session_close(&t);
    }
    return true;
}

static bool cells_alike(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && !memcmp(a->data, b->data, a->length * sizeof(litryn_i64));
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
 * last in a text with footnotes, or in a footnote, it has no text to stand by and takes its own
 * room, as with no wrap. */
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
    };
    for (size_t k = 0; k < sizeof(last) / sizeof(*last); ++k)
    {
        litryn_vector cells[2];
        for (size_t i = 0; i < 2; ++i)
        {
            session t;
            CHECK(session_open(&t, last[k][i], strlen(last[k][i]), true, 0));
            CHECK(t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
            CHECK(text_cells(t.s, 0, &cells[i]));
            session_close(&t);
        }
        CHECK(cells_alike(&cells[0], &cells[1]));
        litryn_vector_destroy(&cells[0]);
        litryn_vector_destroy(&cells[1]);
    }
    puts("PASS an object with a wrap goes with the text after it, under a heading at any place in "
         "a column, and takes its own room last in a text or a footnote");
    return true;
}

/* A warning of `kind` at the source bytes `at`. */
static bool warned_at(session *t, unsigned kind, const char *at)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->s, &length);
    for (size_t i = 0; i < t->report.warning_count; ++i)
    {
        const litryn_publishing_warning *w = &t->report.warnings[i];
        if ((unsigned)w->kind == kind && w->origin.length == strlen(at) &&
            w->origin.start + w->origin.length <= length &&
            !memcmp(bytes + w->origin.start, at, strlen(at)))
        {
            return true;
        }
    }
    return false;
}

/* An object in text anchored off its line with a wrap takes no room, and the text goes around its
 * box as around a page object's at the same box (each set at its column's start): `bounds` at its
 * column's top, `jump`, `wrap-side` at the column's end, and an image. Its place settles: here in
 * two compositions, then in three where the first wraps move an object `above` once, and never
 * where its wrap moves its anchor line to the next column and back (the fourth kept, warning 4061
 * at the wrap, alike every time). Each, edited, kept and verified, is the cold composition; every
 * allocation failure of a settling composition leaves the session as it was. */
static bool anchored_wraps(void)
{
    static const struct
    {
        const char *in_text, *on_page;
    } cases[] = {
        {"\\slab(anchor: top, align: start, wrap: bounds, wrap-gap: 2mm)\n\n",
         "\\slab(x: 18mm, y: 18mm, wrap: bounds, wrap-gap: 2mm)"},
        {"\\slab(anchor: top, align: start, wrap: jump)\n\n",
         "\\slab(x: 18mm, y: 18mm, wrap: jump)"},
        {"\\slab(anchor: top, align: end, wrap: bounds, wrap-side: left)\n\n",
         "\\slab(x: 41mm, y: 18mm, wrap: bounds, wrap-side: left)"},
    };

    static char a[4096], b[4096];
    static const char plain[] = WRAP_HEAD WRAP_PAGE("") WRAP_STORY("");
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        snprintf(a, sizeof(a), "%s%s\\story(s, through: [text]){%s%s\n\n%s\n\n%s}\n", WRAP_HEAD,
                 WRAP_PAGE(""), cases[k].in_text, WRAP_PARAGRAPH, WRAP_PARAGRAPH, WRAP_PARAGRAPH);
        snprintf(b, sizeof(b),
                 "%s\\page(p, size: a5){\\frame(text, x: 18mm, y: 18mm, width: "
                 "112mm, height: 174mm, columns: 2, gutter: 6mm)%s}\n%s",
                 WRAP_HEAD, cases[k].on_page, WRAP_STORY(""));
        CHECK(texts_compare(a, b, true, 2));
        CHECK(texts_compare(a, plain, false, 2));
    }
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
        WRAP_HEAD WRAP_PAGE("\\image(\"images/star.png\", x: 18mm, y: 18mm, width: 20mm, "
                            "wrap: bounds, wrap-gap: 1mm)") WRAP_STORY("");
    CHECK(texts_compare(image_in_text, image_on_page, true, 2));
    cold_file_count = 0;
    /* Twice composed beside a stale place of the object `above`, which the text before it, set
     * below the jump, moves once. */
    static const char twice[] = WRAP_HEAD WRAP_PAGE(
        "") "\\story(s, through: [text]){\\slab(anchor: top, align: start, wrap: jump)\n\n"
            "Short words.\n\n\\slab(anchor: above, align: start, wrap: bounds)\n\n" WRAP_PARAGRAPH
            "}\n";
    session t;
    CHECK(session_open(&t, twice, sizeof(twice) - 1, true, 0));
    CHECK(t.report.wrap_passes == 3 && equals_cold(t.s, &t.report));
    CHECK(!warned_at(&t, LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, "bounds"));
    size_t at = offset_of(t.s, "Short words.");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at, "A few more "));
    at = offset_of(t.s, "wrap: jump");
    CHECK(at != SIZE_MAX && session_edit(&t, at + 6, at + 10, "bounds"));
    at = offset_of(t.s, "wrap: bounds)\n\nA few");
    CHECK(at != SIZE_MAX && session_edit(&t, at, at + strlen("wrap: bounds"), "wrap: none"));
    session_close(&t);
    /* Never settling: one-line paragraphs fill the first column past the jump's height below the
     * object's anchor line, which the jump sends to the next column and back. */
    static char never[8192];
    size_t n = (size_t)snprintf(never, sizeof(never), "%s%s\\story(s, through: [text]){", WRAP_HEAD,
                                WRAP_PAGE(""));
    for (unsigned line = 1; line < 60; ++line)
    {
        n += (size_t)snprintf(never + n, sizeof(never) - n, "%sLine %u.%s",
                              line == 38 ? "\\slab(anchor: top, align: start, wrap: jump)\n\n" : "",
                              line, line + 1 < 60 ? "\n\n" : "}\n");
    }
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(session_open(&t, never, n, true, 0));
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
            at = offset_of(t.s, "Line 2.");
            CHECK(at != SIZE_MAX && session_edit(&t, at + 5, at + 6, "22"));
            CHECK(warned_at(&t, LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, "jump"));
            CHECK(session_edit(&t, at + 5, at + 7, "2"));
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
    CHECK(pair_equal(twice, sizeof(twice) - 1, edits, sizeof(edits) / sizeof(*edits)));
    /* Allocation failures through the settling compositions, sampled across them. */
    CHECK(session_open(&t, twice, sizeof(twice) - 1, true, 0));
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
    printf(
        "PASS objects in text with a wrap: as a page object at their box (bounds, jump, a "
        "side, an image), settled in two and three compositions, unsettled warned alike, kept and "
        "verified, %zu allocation failures; equal to cold\n",
        failed);
    return true;
}

#endif
