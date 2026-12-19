#ifndef LITRYN_COUNTED_WORK_CHECKS_H
#define LITRYN_COUNTED_WORK_CHECKS_H
/* Included by test_publication_locality.c after its sessions, sources and edits. */

/* Counted work: what each stage of a publication made, copied, compared,
 * encoded and walked for one keystroke near the start of plain prose, and of prose with a note on
 * every third paragraph, at 17, 103 and 264 pages, with two pages in view and with every page
 * exact, and for a reveal of the last paragraph. Every stage's counts must be equal at every length
 * but pagination's, which may grow by a few records per page added, and a reveal's, which halves
 * over the text, its lines, its pages and a page's cells and so may grow by a few records each
 * time the document doubles. tests/counted_work.txt lists today's exceptions, each a stage's
 * counts at the three lengths, which a run may not exceed; a row whose stage now passes, or one
 * a run no longer needs, fails until it is taken out. */
enum
{
    WORK_LENGTHS = 3,
    WORK_DOCUMENTS = 2,
    WORK_EDITS = 4,
    WORK_MODES = 2,
    WORK_FIELDS = 5,
    WORK_PAGE_RECORDS = 4,   /* Pagination's records per page added. */
    WORK_REVEAL_RECORDS = 16 /* A reveal's records each time the pages double. */
};

static const char *const work_stages[LITRYN_STAGES] = {
    "realization", "view",           "graph",         "projection",    "layout-inputs",  "shaping",
    "line-breaks", "composer",       "line-geometry", "pagination",    "glyph-geometry", "display",
    "targets",     "page-semantics", "inspection",    "serialization", "html",           "reveal"};
static const char *const work_documents[WORK_DOCUMENTS] = {"prose", "notes"};
static const char *const work_edits[WORK_EDITS] = {"letter", "enter", "backspace", "reveal"};
static const char *const work_modes[WORK_MODES] = {"view", "whole"};
/* Paragraphs giving 17, 103 and 264 pages. */
static const size_t work_paragraphs[WORK_DOCUMENTS][WORK_LENGTHS] = {{247, 1545, 3955},
                                                                     {221, 1337, 3423}};

/* Plain prose of `paragraphs` paragraphs in one paginate, with a note on every third one. */
static size_t work_source(bool notes, size_t paragraphs)
{
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,language:\"en-us\", "
        "align:justify,hyphenate:true,glyph-scaling:(min:99%%,max:101%%),protrusion:true)\n"
        "\\document(style: basic)\n"
        "\\paginate(text,margin:(top:0.75in,right:1in,bottom:0.75in,left:1in)){\n");
    for (size_t p = 0; p < paragraphs && n < CAP; ++p)
    {
        char note[64] = "";
        if (notes && p % 3 == 0)
        {
            snprintf(note, sizeof(note), "\\footnote{A note on paragraph %zu.}", p);
        }
        n += (size_t)snprintf(source + n, CAP - n,
                              "\nParagraph %zu.%s Typography begins with words and spaces. A "
                              "paragraph can choose its lines together so that a short word on "
                              "one line leaves more room for the next sentence. The native "
                              "engine measures every glyph from the supplied font.\n",
                              p, note);
    }
    n += (size_t)snprintf(source + n, CAP > n ? CAP - n : 0, "\n}\n");
    return n < CAP ? n : 0;
}

/* One source edit: `deleted` UTF-16 units before the first `needle` replaced by `insert`. */
static bool work_edit(litryn_editor_session *s, litryn_u64 *revision, litryn_u64 sequence,
                      const char *needle, size_t deleted, const char *insert)
{
    const size_t at = position_of(s, needle);
    CHECK(at != SIZE_MAX && at >= deleted);
    const litryn_editor_source_change change = {at - deleted, at, insert, strlen(insert)};
    const litryn_editor_command command = {.sequence = sequence,
                                           .revision = *revision,
                                           .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                           .changes = &change,
                                           .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    *revision = receipt.update.revision;
    return true;
}

/* A reveal of the story's last paragraph, far past the edits: found on its page when that page
 * is exact, else refused naming it (EDITOR_APP "Protocol"). */
static bool work_reveal(litryn_editor_session *s, litryn_u64 revision, size_t paragraphs)
{
    char needle[48];
    snprintf(needle, sizeof(needle), "Paragraph %zu. ", paragraphs - 1);
    const size_t at = position_of(s, needle);
    CHECK(at != SIZE_MAX);
    const litryn_editor_command command = {.revision = revision, .from = at + 4, .to = at + 4};
    litryn_editor_receipt receipt = {0};
    const litryn_result r = litryn_editor_session_reveal(s, &command, &receipt);
    CHECK(r == LITRYN_OK ? receipt.has_selection && !receipt.reveal_page : receipt.reveal_page > 0);
    return true;
}

/* Each edit's counts in one session of a document at one length: a letter typed twice into one
 * paragraph, two Enters and two Backspaces, each second one counted, then two reveals of the last
 * paragraph, the second counted. */
static bool work_measure(size_t document, size_t length, size_t mode,
                         litryn_stage_work counts[WORK_EDITS], size_t *pages)
{
    litryn_stage_work work = {0};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    native.retention_allocator = litryn_allocator_system();
    native.update_sections = true;
    native.queries_elsewhere = native.glyph_runs = true;
    native.work = &work;
    if (mode == 0)
    {
        native.exact_set = true;
        native.exact_from = 0;
        native.exact_pages = 2;
    }
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    const size_t n = work_source(document == 1, work_paragraphs[document][length]);
    CHECK(n);
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy, source,
                                                  n, NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    *pages = 0;
    litryn_live_snapshot snap;
    litryn_native_edit_view edit;
    if (mode == 1 && litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
        litryn_native_edit_get(snap.interaction, &edit) == LITRYN_OK)
    {
        *pages = edit.pages;
    }
    litryn_u64 revision = report.revision;
    litryn_u64 sequence = 0;

    static const struct
    {
        const char *needle;
        size_t deleted;
        const char *insert;
    } steps[WORK_EDITS][2] = {{{"2. Typography", 0, "Z"}, {"2. Typography", 0, "Z"}},
                              {{"4. Typography", 0, "\n\n"}, {"8. Typography", 0, "\n\n"}},
                              {{"Paragraph 10.", 2, ""}, {"Paragraph 12.", 2, ""}}};

    for (size_t e = 0; e < WORK_EDITS; ++e)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            /* The edit's own work (its source projection) and its publication's. */
            work = (litryn_stage_work){0};
            if (e == WORK_EDITS - 1)
            {
                CHECK(work_reveal(s, revision, work_paragraphs[document][length]));
                continue;
            }
            CHECK(work_edit(s, &revision, ++sequence, steps[e][k].needle, steps[e][k].deleted,
                            steps[e][k].insert));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        counts[e] = work;
    }
    litryn_editor_session_destroy(s);
    return true;
}

static size_t work_field(const litryn_stage_count *c, size_t f)
{
    const size_t fields[WORK_FIELDS] = {c->made, c->copied, c->compared, c->encoded, c->walked};
    return fields[f];
}

/* A known exception: a stage's counts at each length. */
typedef struct work_row
{
    size_t document, edit, mode, stage;
    size_t counts[WORK_LENGTHS][WORK_FIELDS];
    bool used;
} work_row;

static size_t work_name(const char *const *names, size_t count, const char *name)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (!strcmp(names[i], name))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* tests/counted_work.txt: lines "document edit mode stage" and then, per length, the five counts
 * joined by commas; '#' starts a comment. */
static bool work_table(work_row *rows, size_t room, size_t *count)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/tests/counted_work.txt", LITRYN_TEST_ROOT);
    FILE *f = fopen(path, "r");
    CHECK(f);
    *count = 0;
    char line[512];
    bool good = true;
    while (good && fgets(line, sizeof(line), f))
    {
        if (line[0] == '#' || line[0] == '\n')
        {
            continue;
        }
        char names[4][32];
        size_t c[WORK_LENGTHS][WORK_FIELDS];
        const int read = sscanf(
            line, "%31s %31s %31s %31s %zu,%zu,%zu,%zu,%zu %zu,%zu,%zu,%zu,%zu %zu,%zu,%zu,%zu,%zu",
            names[0], names[1], names[2], names[3], &c[0][0], &c[0][1], &c[0][2], &c[0][3],
            &c[0][4], &c[1][0], &c[1][1], &c[1][2], &c[1][3], &c[1][4], &c[2][0], &c[2][1],
            &c[2][2], &c[2][3], &c[2][4]);
        work_row r = {.document = work_name(work_documents, WORK_DOCUMENTS, names[0]),
                      .edit = work_name(work_edits, WORK_EDITS, names[1]),
                      .mode = work_name(work_modes, WORK_MODES, names[2]),
                      .stage = work_name(work_stages, LITRYN_STAGES, names[3])};
        memcpy(r.counts, c, sizeof(c));
        good = read == 19 && r.document != SIZE_MAX && r.edit != SIZE_MAX && r.mode != SIZE_MAX &&
               r.stage != SIZE_MAX && *count < room;
        if (!good)
        {
            fprintf(stderr, "counted_work.txt: bad row: %s", line);
        }
        else
        {
            rows[(*count)++] = r;
        }
    }
    fclose(f);
    return good;
}

/* Whether a stage's counts pass: equal at every length, pagination's growing by at most
 * WORK_PAGE_RECORDS records a page added, or a reveal's by at most WORK_REVEAL_RECORDS each time
 * the pages double. */
static bool work_passes(size_t stage, const litryn_stage_count c[WORK_LENGTHS],
                        const size_t pages[WORK_LENGTHS])
{
    for (size_t l = 1; l < WORK_LENGTHS; ++l)
    {
        size_t doublings = 0;
        while (pages[0] && pages[0] << doublings < pages[l])
        {
            ++doublings;
        }
        for (size_t f = 0; f < WORK_FIELDS; ++f)
        {
            const size_t first = work_field(&c[0], f);
            const size_t here = work_field(&c[l], f);
            const size_t allowed = stage == LITRYN_STAGE_PAGINATION && pages[l] > pages[0]
                                       ? first + WORK_PAGE_RECORDS * (pages[l] - pages[0])
                                   : stage == LITRYN_STAGE_REVEAL
                                       ? first + WORK_REVEAL_RECORDS * doublings
                                       : first;
            const bool grows = stage == LITRYN_STAGE_PAGINATION || stage == LITRYN_STAGE_REVEAL;
            if (here > allowed || (!grows && here != first))
            {
                return false;
            }
        }
    }
    return true;
}

static void work_print(FILE *f, size_t d, size_t e, size_t m, size_t stage,
                       const litryn_stage_count c[WORK_LENGTHS])
{
    fprintf(f, "%s %s %s %s", work_documents[d], work_edits[e], work_modes[m], work_stages[stage]);
    for (size_t l = 0; l < WORK_LENGTHS; ++l)
    {
        fprintf(f, " %zu,%zu,%zu,%zu,%zu", c[l].made, c[l].copied, c[l].compared, c[l].encoded,
                c[l].walked);
    }
    fprintf(f, "\n");
}

/* With `table`, prints every row the table needs for this build's counts instead of checking. */
static bool counted_work(bool table)
{
    static work_row rows[WORK_DOCUMENTS * WORK_EDITS * WORK_MODES * LITRYN_STAGES];
    size_t row_count = 0;
    CHECK(table || work_table(rows, sizeof(rows) / sizeof(*rows), &row_count));
    bool counted_stages[LITRYN_STAGES] = {0};
    bool good = true;
    for (size_t d = 0; d < WORK_DOCUMENTS; ++d)
    {
        static litryn_stage_work counts[WORK_MODES][WORK_LENGTHS][WORK_EDITS];
        size_t pages[WORK_LENGTHS] = {0};
        for (size_t m = 0; m < WORK_MODES; ++m)
        {
            for (size_t l = 0; l < WORK_LENGTHS; ++l)
            {
                size_t shown = 0;
                CHECK(work_measure(d, l, m, counts[m][l], &shown));
                pages[l] = m == 1 ? shown : pages[l];
            }
        }
        if (!table)
        {
            printf("%s: %zu, %zu and %zu pages\n", work_documents[d], pages[0], pages[1], pages[2]);
        }
        for (size_t e = 0; e < WORK_EDITS; ++e)
        {
            for (size_t m = 0; m < WORK_MODES; ++m)
            {
                for (size_t stage = 0; stage < LITRYN_STAGES; ++stage)
                {
                    litryn_stage_count c[WORK_LENGTHS];
                    for (size_t l = 0; l < WORK_LENGTHS; ++l)
                    {
                        c[l] = counts[m][l][e].stage[stage];
                        for (size_t f = 0; f < WORK_FIELDS; ++f)
                        {
                            counted_stages[stage] |= work_field(&c[l], f) != 0;
                        }
                    }
                    const bool passes = work_passes(stage, c, pages);
                    if (table)
                    {
                        if (!passes)
                        {
                            work_print(stdout, d, e, m, stage, c);
                        }
                        continue;
                    }
                    work_row *known = NULL;
                    for (size_t i = 0; i < row_count && !known; ++i)
                    {
                        known = rows[i].document == d && rows[i].edit == e && rows[i].mode == m &&
                                        rows[i].stage == stage
                                    ? &rows[i]
                                    : NULL;
                    }
                    bool within = known != NULL;
                    for (size_t l = 0; known && l < WORK_LENGTHS; ++l)
                    {
                        for (size_t f = 0; f < WORK_FIELDS; ++f)
                        {
                            within = within && work_field(&c[l], f) <= known->counts[l][f];
                        }
                    }
                    if (known)
                    {
                        known->used = true;
                    }
                    if (passes != !known || (known && !within))
                    {
                        fprintf(stderr, passes  ? "counted work now passes; take its row out:\n"
                                        : known ? "counted work beyond its row:\n"
                                                : "counted work grows with the document:\n");
                        work_print(stderr, d, e, m, stage, c);
                        good = false;
                    }
                }
            }
        }
    }
    for (size_t stage = 0; !table && stage < LITRYN_STAGES; ++stage)
    {
        if (!counted_stages[stage])
        {
            printf("counts nothing yet: %s\n", work_stages[stage]);
        }
    }
    for (size_t i = 0; i < row_count; ++i)
    {
        if (!rows[i].used)
        {
            fprintf(stderr, "counted_work.txt: a row no run needs: %s %s %s %s\n",
                    work_documents[rows[i].document], work_edits[rows[i].edit],
                    work_modes[rows[i].mode], work_stages[rows[i].stage]);
            good = false;
        }
    }
    return good;
}

#endif
