/* Enter, Backspace and Delete beside structure, pictures and edge objects; undo steps. */
#include "test_editor_session.h"

/* Enter at a paragraph's start writes the new empty paragraph before it and leaves the caret at
 * the text's start (EDITING "Enter"), so typing next goes before that text; at a
 * paragraph's end the caret is on the new empty paragraph, which typing fills. At the root, inside
 * a \block (the marker inside its brace) and before an object starting its paragraph; each
 * result equal to cold, and Undo of both steps restores the bytes. */
static bool enter_at_paragraph_edge_caret(void)
{
#define EC_HEAD "\\style(b,leading:16pt)\n\\paginate(s){"

    static const struct
    {
        const char *source, *at, *expected;
        bool end;
    } rows[] = {
        {EC_HEAD "Hello}\n", "Hello", EC_HEAD "\\blankline\n\nXHello}\n", false},
        {EC_HEAD "Oars and\\footnote{Wet.} rope.}\n", "Oars",
         EC_HEAD "\\blankline\n\nXOars and\\footnote{Wet.} rope.}\n", false},
        {EC_HEAD "Hi\\footnote{N}}\n", "Hi", EC_HEAD "\\blankline\n\nXHi\\footnote{N}}\n", false},
        {EC_HEAD "A\n\nHello}\n", "Hello", EC_HEAD "A\n\n\\blankline\n\nXHello}\n", false},
        {EC_HEAD "A\n\n\\block(b){Hello}}\n", "Hello",
         EC_HEAD "A\n\n\\block(b){\\blankline\n\nXHello}}\n", false},
        {EC_HEAD "\\page-number lead}\n", "\\page-number",
         EC_HEAD "\\blankline\n\nX\\page-number lead}\n", false},
        {EC_HEAD "Hello}\n", "}\n", EC_HEAD "Hello\n\nX}\n", true},
    };

#undef EC_HEAD
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        const char *source = rows[row].source;
        const size_t at = (size_t)(strstr(source, rows[row].at) - source);
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2073, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_receipt receipt;
        litryn_editor_command q = {
            .revision = litryn_editor_session_state(session).revision, .from = at, .to = at};
        CHECK(litryn_editor_session_reveal(session, &q, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = receipt.reveal,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(relocated_caret(session, &caret));
        c = (litryn_editor_command){.sequence = 2,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .target = caret,
                                    .text = "X",
                                    .length = 1};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        if (!bytes_are(session, rows[row].expected))
        {
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "Enter at a paragraph's %s: row %zu wrote %.*s\n",
                    rows[row].end ? "end" : "start", row, (int)length, bytes);
            CHECK(false);
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        for (litryn_u64 step = 0; step < 2; ++step)
        {
            c = (litryn_editor_command){.sequence = 3 + step,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
    }
    puts("PASS Enter at a paragraph's start keeps the caret at its text (root, \\block, before an "
         "object); at its end the caret is on the new paragraph; equal to cold, Undo exact");
    return true;
}

/* Backspace before a field starting its paragraph joins that paragraph to the one before, and
 * Delete after a field ending its paragraph joins the one after (EDITING "Stops"):
 * beside text, a field and an empty paragraph, for each field kind and an inline
 * picture, the separator removed as a Text edge's join removes it (a bare name followed by a
 * letter ends with `{}`), equal to cold, Undo exact, plain and with reuse verified. */
static bool object_edge_joins(void)
{
#define OJ_HEAD "\\style(b,leading:16pt)\n" OJ_ART "\\paginate(s){"
#define OJ_ART "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n"

    static const struct
    {
        const char *source, *field, *expected;
        bool forward, text_side;
    } rows[] = {
        {OJ_HEAD "Lead\n\n\\page-number tail}\n", "\\page-number",
         OJ_HEAD "Lead\\page-number tail}\n", false, true},
        {OJ_HEAD "Lead \\page-number\n\nNext}\n", "\\page-number",
         OJ_HEAD "Lead \\page-number()Next}\n", true, true},
        {OJ_HEAD "Lead\n\n\\page-count tail}\n", "\\page-count", OJ_HEAD "Lead\\page-count tail}\n",
         false, true},
        {OJ_HEAD "Lead \\page-count\n\nNext}\n", "\\page-count",
         OJ_HEAD "Lead \\page-count()Next}\n", true, true},
        {OJ_HEAD "\\heading(t){T}\n\nLead\n\n\\ref(t) tail}\n", "\\ref(t)",
         OJ_HEAD "\\heading(t){T}\n\nLead\\ref(t) tail}\n", false, true},
        {OJ_HEAD "\\heading(t){T}\n\nLead \\ref(t)\n\nNext}\n", "\\ref(t)",
         OJ_HEAD "\\heading(t){T}\n\nLead \\ref(t)Next}\n", true, true},
        {OJ_HEAD "Lead\\footnote{n}\n\nNext}\n", "\\footnote{n}",
         OJ_HEAD "Lead\\footnote{n}Next}\n", true, true},
        {OJ_HEAD "Lead\n\n\\mark tail}\n", "\\mark", OJ_HEAD "Lead\\mark tail}\n", false, true},
        {OJ_HEAD "Lead \\mark\n\nNext}\n", "\\mark", OJ_HEAD "Lead \\mark()Next}\n", true, true},
        /* A paragraph holding only the field. */
        {OJ_HEAD "Lead\n\n\\page-number}\n", "\\page-number", OJ_HEAD "Lead\\page-number}\n", false,
         true},
        {OJ_HEAD "\\page-number\n\nNext}\n", "\\page-number", OJ_HEAD "\\page-number()Next}\n",
         true, true},
        /* A field on either side. */
        {OJ_HEAD "Lead \\page-number\n\n\\page-count tail}\n", "\\page-count",
         OJ_HEAD "Lead \\page-number\\page-count tail}\n", false, false},
        {OJ_HEAD "Lead \\page-number\n\n\\page-count tail}\n", "\\page-number",
         OJ_HEAD "Lead \\page-number\\page-count tail}\n", true, false},
        /* In a \\block's body the join is the flow's, the object at its seam: the same bytes. */
        {OJ_HEAD "\\block(b){Lead\n\n\\page-number tail}}\n", "\\page-number",
         OJ_HEAD "\\block(b){Lead\\page-number tail}}\n", false, true},
        {OJ_HEAD "\\block(b){Lead \\page-number\n\nNext}}\n", "\\page-number",
         OJ_HEAD "\\block(b){Lead \\page-number()Next}}\n", true, true},
        {OJ_HEAD "\\block(b){Lead\n\n\\mark tail}}\n", "\\mark",
         OJ_HEAD "\\block(b){Lead\\mark tail}}\n", false, true},
        {OJ_HEAD "\\block(b){Lead\\footnote{n}\n\nNext}}\n", "\\footnote{n}",
         OJ_HEAD "\\block(b){Lead\\footnote{n}Next}}\n", true, true},
        {OJ_HEAD "\\block(b){Lead \\page-number\n\n\\page-count tail}}\n", "\\page-count",
         OJ_HEAD "\\block(b){Lead \\page-number\\page-count tail}}\n", false, false},
        {OJ_HEAD "\\block(b){Lead \\page-number\n\n\\page-count tail}}\n", "\\page-number",
         OJ_HEAD "\\block(b){Lead \\page-number\\page-count tail}}\n", true, false},
        {OJ_HEAD "\\block(b){Lead\n\n\\blankline()\n\n\\page-number tail}}\n", "\\page-number",
         OJ_HEAD "\\block(b){Lead\n\n\\page-number tail}}\n", false, false},
        {OJ_HEAD "\\block(b){Lead \\page-number\n\n\\blankline()\n\nNext}}\n", "\\page-number",
         OJ_HEAD "\\block(b){Lead \\page-number\n\nNext}}\n", true, false},
        /* An empty paragraph beside goes, as from a Text's edge. */
        {OJ_HEAD "Lead\n\n\\blankline()\n\n\\page-number tail}\n", "\\page-number",
         OJ_HEAD "Lead\n\n\\page-number tail}\n", false, false},
        {OJ_HEAD "Lead \\page-number\n\n\\blankline()\n\nNext}\n", "\\page-number",
         OJ_HEAD "Lead \\page-number\n\nNext}\n", true, false},
    };

#undef OJ_HEAD
#undef OJ_ART
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    size_t failures = 0;
    for (int mode = 0; mode < 4; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            const char *source = rows[row].source;
            const char *found = strstr(strstr(source, "\\paginate(s){"), rows[row].field);
            CHECK(found);
            /* Modes 2 and 3: the same join from the Text on the other side of the separator. */
            const bool text_side = mode >= 2;
            if (text_side && !rows[row].text_side)
            {
                continue;
            }
            const bool forward = rows[row].forward != text_side;
            size_t at =
                (size_t)(found - source) + (rows[row].forward ? strlen(rows[row].field) : 0);
            if (text_side)
            {
                at = rows[row].forward ? at + 2 : at - 2;
            }
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode & 1)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2074, &policy,
                                                          source, strlen(source), NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_editor_receipt receipt;
            litryn_editor_command q = {
                .revision = litryn_editor_session_state(session).revision, .from = at, .to = at};
            CHECK(litryn_editor_session_reveal(session, &q, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            litryn_editor_command c = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = receipt.reveal,
                                       .action = forward ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                         : LITRYN_LIVE_EDIT_DELETE_BACKWARD};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (!committed || !bytes_are(session, rows[row].expected))
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "object edge join: row %zu mode %d %s (status %d): %.*s\n", row,
                        mode, committed ? "committed" : "refused", (int)receipt.status, (int)length,
                        bytes);
                ++failures;
                litryn_editor_session_destroy(session);
                continue;
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* The caret stays at the seam, at the object's edge: typed text goes there (after an
             * empty options `()` that end a bare name before it). */
            const char *expected = rows[row].expected;
            const char *field = strstr(strstr(expected, "\\paginate(s){"), rows[row].field);
            CHECK(field);
            size_t seam = (size_t)(field - expected);
            if (rows[row].forward)
            {
                seam += strlen(rows[row].field);
                seam += strncmp(expected + seam, "()", 2) ? 0 : 2;
            }
            size_t name = seam;
            while (name && ((expected[name - 1] >= 'a' && expected[name - 1] <= 'z') ||
                            (expected[name - 1] >= 'A' && expected[name - 1] <= 'Z') ||
                            expected[name - 1] == '-'))
            {
                --name;
            }
            const bool bare = name < seam && name && expected[name - 1] == '\\';
            char typed[512];
            CHECK(snprintf(typed, sizeof(typed), "%.*s%sX%s", (int)seam, expected, bare ? "()" : "",
                           expected + seam) < (int)sizeof(typed));
            litryn_live_edit_target caret;
            CHECK(relocated_caret(session, &caret));
            c = (litryn_editor_command){.sequence = 2,
                                        .revision = litryn_editor_session_state(session).revision,
                                        .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                        .target = caret,
                                        .text = "X",
                                        .length = 1};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            if (!bytes_are(session, typed))
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "object edge join: row %zu mode %d typed at %.*s\n", row, mode,
                        (int)length, bytes);
                ++failures;
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            for (litryn_u64 step = 0; step < 2; ++step)
            {
                c = (litryn_editor_command){.sequence = 3 + step,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
            CHECK(bytes_are(session, source));
            litryn_editor_session_destroy(session);
        }
    }
    CHECK(!failures);
    {
        /* As the editor sends it: Enter before a field in its paragraph's middle, then Backspace
         * at the caret the split left (with the range to its adjacent stop, where the host finds
         * one), gives back the bytes, the space staying where it is written. */
        static const char source[] = "\\paginate(s){Page \\page-number}\n";
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2075, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_receipt receipt;
        const size_t at = (size_t)(strstr(source, "\\page-number") - source);
        litryn_editor_command q = {
            .revision = litryn_editor_session_state(session).revision, .from = at, .to = at};
        CHECK(litryn_editor_session_reveal(session, &q, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = receipt.reveal,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed &&
              bytes_are(session, "\\paginate(s){Page \n\n\\page-number}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(relocated_caret(session, &caret));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_hit hit;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, false,
                                          &hit) == LITRYN_OK);
        if (hit.outcome == LITRYN_NATIVE_EDIT_CARET)
        {
            caret.focus = hit.stop.id;
        }
        c = (litryn_editor_command){.sequence = 2,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .target = caret,
                                    .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
              bytes_are(session, "\\paginate(s){Page \\page-number}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
    }
    puts("PASS Backspace before a field starting its paragraph and Delete after one ending it join "
         "the paragraphs (and from the Text across the separator), for page numbers, page counts, "
         "references, notes and pictures, beside text, a field and an empty paragraph; the caret "
         "stays at the seam; equal to cold, Undo exact, plain and with reuse verified");
    return true;
}

/* Enter over a selection in a \block stays in its body: the block is the separator's container,
 * neither closed nor reopened, while a fixed scope inside it is closed and reopened round the new
 * paragraph break; in root text as before. Random Delete, typing and Enter over ranges, and
 * Backspace and Delete at a caret, in blocks and root text
 * each commit equal to cold with their braces kept (typing may change a heading's text), or
 * refuse with the bytes kept. */
static bool enter_over_selection_in_block(void)
{
#define ES_STYLE "\\style(b,leading:15pt)\n\\paginate(s){"

    static const struct
    {
        const char *source;
        size_t from, to; /* Logical: from's before side to to's after side. */
        const char *expected;
    } rows[] = {
        {ES_STYLE "\\block(b){ab cd\n\nef gh\n\nij}}\n", 1, 4,
         ES_STYLE "\\block(b){a\n\nd\n\nef gh\n\nij}}\n"},
        {ES_STYLE "\\block(b){x \\emph{ab cd} y}}\n", 3, 6,
         ES_STYLE "\\block(b){x \\emph{a}\n\n\\emph{d} y}}\n"},
        {ES_STYLE "ab cd}\n", 1, 4, ES_STYLE "a\n\nd}\n"},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1972, &policy,
                                                      rows[row].source, strlen(rows[row].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, NULL, true, 1,
                         &committed) &&
              committed && bytes_are(session, rows[row].expected));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
    }
    static const char *const sources[] = {
        ES_STYLE "\\block(b){ab cd\n\nef \\emph{gh ij}\n\nkl mn}}\n",
        ES_STYLE "\\block(b){\\heading{Head}\n\nab cd\n\n\\list{\\item{one}}\n\nef gh}}\n",
        ES_STYLE "\\block(b){ab cd\n\n\\blankline()\n\nef gh\n\nij}}\n",
        ES_STYLE "ab cd\n\nef \\emph{gh ij}\n\nkl}\n",
    };
    for (size_t k = 0; k < sizeof(sources) / sizeof(*sources); ++k)
    {
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1973, &policy,
                                                      sources[k], strlen(sources[k]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t commits = 0;
        CHECK(random_range_edits(session, 0xb10c + k, 40, true, NULL, 0, &commits));
        printf("Enter over a selection in a block: source %zu, %zu of 40 random edits "
               "committed\n",
               k, commits);
        CHECK(commits > 5);
        litryn_editor_session_destroy(session);
    }
    CHECK(!memory.live_count);
#undef ES_STYLE
    puts("PASS Enter over a selection in a block stays in its body");
    return true;
}

/* Backspace at a block paragraph's start and Delete at its end join it to its neighbour across
 * their blank line, as in root text, or take away an empty paragraph's marker there; Delete before
 * a list joins its first item, and Backspace after a heading joins the paragraph to it.
 * Each commit equals a cold compile. */
static bool paragraph_join_in_block(void)
{
#define PJ "\\style(b,leading:15pt)\n\\paginate(s){"

    static const struct
    {
        const char *source;
        size_t at;
        bool after;
        size_t nth;
        bool forward;
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {PJ "\\block(b){ab cd\n\nef gh}}\n", 5, false, 0, false, PJ "\\block(b){ab cdef gh}}\n"},
        {PJ "\\block(b){ab cd\n\nef gh}}\n", 5, true, 0, true, PJ "\\block(b){ab cdef gh}}\n"},
        {PJ "ab cd\n\nef gh}\n", 5, false, 0, false, PJ "ab cdef gh}\n"},
        {PJ "\\block(b){\\heading{Head}\n\nab cd\n\nef gh}}\n", 9, false, 0, false,
         PJ "\\block(b){\\heading{Head}\n\nab cdef gh}}\n"},
        /* Backspace after a heading joins the paragraph to the heading (as after Enter's split). */
        {PJ "\\block(b){\\heading{Head}\n\nab cd\n\nef gh}}\n", 4, false, 0, false,
         PJ "\\block(b){\\heading{Headab cd}\n\nef gh}}\n"},
        /* Delete before a list takes its first item's text, as Word joins the next paragraph. */
        {PJ "\\block(b){ab cd\n\n\\list{\\item{one}}\n\nef gh}}\n", 5, true, 0, true,
         PJ "\\block(b){ab cdone\n\nef gh}}\n"},
        /* An empty paragraph between: Backspace from the next one, Delete from the one before,
         * Backspace and Delete on the empty one itself. */
        {PJ "\\block(b){ab cd\n\n\\blankline()\n\nef gh}}\n", 5, false, 1, false,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        {PJ "\\block(b){ab cd\n\n\\blankline()\n\nef gh}}\n", 5, true, 0, true,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        {PJ "\\block(b){ab cd\n\n\\blankline()\n\nef gh}}\n", 5, false, 0, false,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        {PJ "\\block(b){ab cd\n\n\\blankline()\n\nef gh}}\n", 5, false, 0, true,
         PJ "\\block(b){ab cd\n\nef gh}}\n"},
        /* Explicit spaces each side both stay. */
        {PJ "\\block(b){ab \\space()\n\n\\space()cd}}\n", 4, false, 0, false,
         PJ "\\block(b){ab \\space()\\space()cd}}\n"},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1974, &policy,
                                                      rows[row].source, strlen(rows[row].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(caret_delete(session, rows[row].at, rows[row].after, rows[row].nth, rows[row].forward,
                           1, &committed));
        if (committed != (rows[row].expected != NULL))
            fprintf(stderr, "paragraph join in a block: row %zu %s\n", row,
                    committed ? "committed" : "refused");
        CHECK(committed == (rows[row].expected != NULL));
        CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
        if (committed)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
    CHECK(!memory.live_count);
#undef PJ
    puts("PASS a block's paragraphs join across their blank line");
    return true;
}

/* Text in a heading, a list item, a caption and a table's cells takes Backspace, Delete and a
 * selection's Delete in place, in a block or in root text, each equal to a cold compile (random
 * edits too, with their braces kept). Deleting the last text of a heading, a caption or an item
 * leaves `\heading{}`, `\caption{}` or `\item{}` with its number, label or marker; a written
 * \cell(…){…} is emptied to `{}`, a bare cell's text written `\cell{}` (an empty bare cell is a
 * generated, read-only no-break space); a range from one item into the next joins them, one
 * across a `|` clears each cell's part (EDITING "The general edit"). */
static bool deletion_in_structure_text(void)
{
#define DT "\\style(b,leading:15pt)\n\\paginate(s){"
#define DTF(caption) \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\paginate(s){\\block(b){ab\n\n\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){\\mark}\n" \
    "\\caption{" caption "}}\n\ncd}}\n"

    static const struct
    {
        const char *source;
        size_t from, to;      /* Logical: from's before side to to's after side. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        /* Heading text: "Head" 0-3. */
        {DT "\\heading{Head}\n\nab}\n", 1, 2, DT "\\heading{Had}\n\nab}\n"},
        {DT "\\block(b){\\heading{Head}\n\nab}}\n", 1, 3, DT "\\block(b){\\heading{Hd}\n\nab}}\n"},
        {DT "\\heading{H}\n\nab}\n", 0, 1, DT "\\heading{}\n\nab}\n"},
        {DT "\\heading{Head}\n\nab}\n", 3, 4, DT "\\heading{Hea}\n\nab}\n"},
        {DT "\\block(b){\\heading{Head}\n\nab}}\n", 0, 1, DT "\\block(b){\\heading{ead}\n\nab}}\n"},
        /* List items: the marker takes three logical bytes, "ab cd" 3-7, "ef" 11-12. */
        {DT "\\list{\\item{ab cd}\\item{ef}}}\n", 4, 5, DT "\\list{\\item{a cd}\\item{ef}}}\n"},
        {DT "\\block(b){x\n\n\\list{\\item{ab cd}\\item{ef}}}}\n", 5, 6,
         DT "\\block(b){x\n\n\\list{\\item{a cd}\\item{ef}}}}\n"},
        {DT "\\list{\\item{ab cd}\\item{ef}}}\n", 11, 13, DT "\\list{\\item{ab cd}\\item{}}}\n"},
        {DT "\\list{\\item{ab\n\ncd}}}\n", 4, 5, DT "\\list{\\item{a\n\ncd}}}\n"},
        {DT "\\list{\\item{ab cd}\\item{ef}}}\n", 6, 12, DT "\\list{\\item{ab f}}}\n"},
        /* Table cells: "ab" 0-1, "cd" 2-3, the written cell's "e" 4, "f" 5. */
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 0, 1,
         DT "\\table{\\row{b | cd}\n\\row{\\cell{e} | f}}}\n"},
        {DT "\\block(b){x\n\n\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}}\n", 4, 5,
         DT "\\block(b){x\n\n\\table{\\row{ab | c}\n\\row{\\cell{e} | f}}}}\n"},
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 4, 5,
         DT "\\table{\\row{ab | cd}\n\\row{\\cell{} | f}}}\n"},
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 5, 6,
         DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | \\cell{}}}}\n"},
        {DT "\\table{\\row{ab | cd}\n\\row{\\cell{e} | f}}}\n", 1, 3,
         DT "\\table{\\row{a | d}\n\\row{\\cell{e} | f}}}\n"},
        /* A caption's text: "ab" 0-1, the caption 12 on. */
        {DTF("cap tion"), 13, 14, DTF("cp tion")},
        {DTF("c"), 12, 13, DTF("")},
    };

    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1975, &policy,
                                                      rows[row].source, strlen(rows[row].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, "", false, 1,
                         &committed));
        if (committed != (rows[row].expected != NULL))
            fprintf(stderr, "deletion in structure text: row %zu %s\n", row,
                    committed ? "committed" : "refused");
        CHECK(committed == (rows[row].expected != NULL));
        CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
        if (committed)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
    /* Random edits over every stop of structure in a block: each equal to cold, braces kept. */
    static const char *const sources[] = {
        DTF("cap tion"),
        DT "\\block(b){\\heading{Head line}\n\nab cd\n\n\\list{\\item{one two}\\item{three}}\n\n"
           "\\table{\\row{kl mn | op}\n\\row{\\cell{qr st} | uv}}\n\nwx}}\n",
        DT "\\heading{Head line}\n\n\\list{\\item{one two}\\item{three}}\n\n"
           "\\table{\\row{kl mn | op}\n\\row{\\cell{qr st} | uv}}}\n",
    };
    for (size_t k = 0; k < sizeof(sources) / sizeof(*sources); ++k)
    {
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1976, &policy,
                                                      sources[k], strlen(sources[k]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t commits = 0;
        CHECK(random_range_edits(session, 0x7e57 + k, 60, true, NULL, 0, &commits));
        printf("deletion in structure text: source %zu, %zu of 60 random edits committed\n", k,
               commits);
        CHECK(commits > 5);
        litryn_editor_session_destroy(session);
    }
    CHECK(!memory.live_count);
#undef DT
#undef DTF
    puts("PASS deletion in heading, item and cell text");
    return true;
}

/* Deleting beside structure: in a \block body, the paragraphs beside a heading, a list
 * and a table take Backspace, Delete and a selection's Delete, each equal to a cold compile, the
 * structure an opaque neighbour the range never projects; a range into the heading or over the
 * list is the general edit's; random deletions anywhere either commit equal to cold or refuse
 * unchanged. */
static bool deletion_beside_structure(void)
{
#define DS_HEAD "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{Head}\n\n"
#define DS_TAIL "\n\n\\list{\\item{one}}\n\nij\n\n\\table{\\row{kl | mn}}\n\nop}}\n"
#define DS_NESTED(before, after) \
    "\\style(b,leading:15pt)\n\\style(c,leading:18pt)\n\\paginate(s){\\block(b){" before \
    "\n\n\\block(c){ef}\n\n" after "}}\n"
#define DS_FIGURE(first) \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\paginate(s){\\block(b){" first "\n\n\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){" \
    "\\mark}\n\\caption{cap}}\n\ncd\\endnote{n}\n\n\\endnotes}}\n"
    static const char source[] = DS_HEAD "ab cd\n\nef gh" DS_TAIL;

    /* Logical bytes: Head 0-3, "ab cd" 4-8, "ef gh" 9-13, the item's marker and "one" 14-19,
     * "ij" 20-21, the cells "kl" 22-23 and "mn" 24-25, "op" 26-27. */
    static const struct
    {
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *text;     /* NULL: Enter. */
        const char *expected; /* NULL: refused. */
    } rows[] = {
        /* Backspace in "ab cd", Delete at "ef gh"'s start, a selection's Delete. */
        {6, false, 5, true, "", DS_HEAD "a cd\n\nef gh" DS_TAIL},
        {9, false, 10, true, "", DS_HEAD "ab cd\n\nf gh" DS_TAIL},
        {5, false, 8, true, "", DS_HEAD "ad\n\nef gh" DS_TAIL},
        /* Before the separator; a word after a space at a paragraph's end takes that along and
         * keeps the blank line. */
        {8, false, 9, true, "", DS_HEAD "ab c\n\nef gh" DS_TAIL},
        {12, false, 14, true, "", DS_HEAD "ab cd\n\nef" DS_TAIL},
        /* Between the list and the table; after the table. */
        {20, false, 21, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nj\n\n"
                 "\\table{\\row{kl | mn}}\n\nop}}\n"},
        {28, true, 27, false, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nij\n\n"
                 "\\table{\\row{kl | mn}}\n\no}}\n"},
        /* Typing over a selection; a space typed at a paragraph's end. */
        {5, false, 8, true, "Z", DS_HEAD "aZd\n\nef gh" DS_TAIL},
        {14, true, 14, true, " ", DS_HEAD "ab cd\n\nef gh\\space" DS_TAIL},
        /* A range across "ab cd" and "ef gh"'s blank line; a whole
         * paragraph beside the heading, between the list and the table, after it: one persistent
         * blank each. */
        {8, false, 10, true, "", DS_HEAD "ab cf gh" DS_TAIL},
        {4, false, 9, true, "", DS_HEAD "\\blankline\n\nef gh" DS_TAIL},
        {20, false, 22, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\n\\blankline\n\n"
                 "\\table{\\row{kl | mn}}\n\nop}}\n"},
        {26, false, 28, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nij\n\n"
                 "\\table{\\row{kl | mn}}\n\n\\blankline}}\n"},
        /* Enter over a selection beside the heading (enter_beside_structure has the rest). */
        {5, false, 8, true, NULL, DS_HEAD "a\n\nd\n\nef gh" DS_TAIL},
        /* The general edit (EDITING "The general edit"): the selection of the heading's end and
         * "ab cd"'s start joins the two, as Delete there does; a range whose two kept sides are
         * spaces keeps one; from the heading's text the rest joins the heading; over the list it
         * goes. */
        {4, false, 4, true, "",
         "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{Headab cd}\n\nef gh" DS_TAIL},
        {7, false, 11, true, "", DS_HEAD "ab gh" DS_TAIL},
        {2, false, 6, true, "",
         "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{He cd}\n\nef gh" DS_TAIL},
        {11, false, 21, true, "", DS_HEAD "ab cd\n\nefj\n\n\\table{\\row{kl | mn}}\n\nop}}\n"},
        /* In the item's and a cell's own text, in place. */
        {17, false, 18, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{ne}}\n\nij\n\n"
                 "\\table{\\row{kl | mn}}\n\nop}}\n"},
        {22, false, 23, true, "",
         DS_HEAD "ab cd\n\nef gh\n\n\\list{\\item{one}}\n\nij\n\n"
                 "\\table{\\row{l | mn}}\n\nop}}\n"},
    };

    static const char *const structure[] = {"\\heading{Head}", "\\list{\\item{one}}",
                                            "\\table{\\row{kl | mn}}"};
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        case_line = (int)row;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1970, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, rows[row].from, rows[row].from_after, rows[row].to,
                         rows[row].to_after, rows[row].text, !rows[row].text, 1, &committed));
        if (committed != (rows[row].expected != NULL))
            fprintf(stderr, "deletion beside structure: row %zu %s\n", row,
                    committed ? "committed" : "refused");
        CHECK(committed == (rows[row].expected != NULL));
        CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : source));
        if (committed)
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            CHECK(braces_kept(source, sizeof(source) - 1, bytes, length));
            /* Each structure whose own text the row leaves as it was. */
            const char *kept[3];
            size_t count = 0;
            for (size_t s = 0; s < 3; ++s)
                if (strstr(rows[row].expected, structure[s]))
                    kept[count++] = structure[s];
            CHECK(structure_kept(session, kept, count));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }

    /* With no heading in the block, and in root text: a whole paragraph among others;
     * the only paragraph beside a heading, deleted whole, leaves the block's persistent blank. */
    static const struct
    {
        const char *source;
        size_t from, to;
        const char *expected;
    } others[] = {
        {"\\style(b,leading:15pt)\n\\paginate(s){\\block(b){ab cd\n\nef gh\n\nij}}\n", 5, 10,
         "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){ab cd\n\n\\blankline\n\nij}}\n"},
        {"\\style(b,leading:15pt)\n\\paginate(s){ab cd\n\nef gh\n\nij}\n", 5, 10,
         "\\style(b,leading:15pt)\n\\paginate(s){ab cd\n\n\\blankline\n\nij}\n"},
        {"\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{H}\n\nab}}\n", 1, 3,
         "\\style(b,leading:15pt)\n\\paginate(s){\\block(b){\\heading{H}\n\n\\blankline}}\n"},
        /* Beside a nested block: before it, after it, a word after a space before it. */
        {DS_NESTED("ab cd", "gh ij"), 1, 2, DS_NESTED("a cd", "gh ij")},
        {DS_NESTED("ab cd", "gh ij"), 8, 9, DS_NESTED("ab cd", "g ij")},
        {DS_NESTED("ab cd", "gh ij"), 3, 5, DS_NESTED("ab", "gh ij")},
        /* Beside a figure, a paragraph holding an endnote and the endnotes: Backspace in "ab". */
        {DS_FIGURE("ab"), 1, 2, DS_FIGURE("a")},
    };

    for (size_t k = 0; k < sizeof(others) / sizeof(*others); ++k)
    {
        case_line = 100 + (int)k;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1970, &policy,
                                                      others[k].source, strlen(others[k].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        bool committed;
        CHECK(range_edit(session, others[k].from, false, others[k].to, true, "", false, 1,
                         &committed));
        if (committed != (others[k].expected != NULL))
            fprintf(stderr, "deletion beside structure: other %zu %s\n", k,
                    committed ? "committed" : "refused");
        CHECK(committed == (others[k].expected != NULL));
        CHECK(bytes_are(session, others[k].expected ? others[k].expected : others[k].source));
        if (committed)
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        }
        litryn_editor_session_destroy(session);
    }
    /* Random one- and few-cluster deletions over every stop, the item's and cells' text among
     * them: each commits equal to cold with its braces kept, or refuses with the bytes kept. */
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1971, &policy,
                                                  source, sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    size_t commits = 0;
    CHECK(random_range_edits(session, 0x5eed, 40, false, NULL, 0, &commits));
    printf("deletion beside structure: %zu of 40 random deletions committed\n", commits);
    CHECK(commits > 5);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#undef DS_HEAD
#undef DS_TAIL
#undef DS_FIGURE
#undef DS_NESTED
    puts("PASS deletion beside a heading, a list and a table in a block");
    return true;
}

/* Typing over a selection across a \\block's or a wrapper's blank line, and the Unicode seam a
 * join or a deletion leaves in either, as the result shows it: typed text makes the paragraphs one,
 * the caret after it; a scalar after the seam joins as written unless it would make one grapheme
 * with the text before (a combining mark), which
 * is refused with the bytes kept, in root text as in a flow. Each commit is equal to cold, one Undo
 * step, Undo and Redo exact, the caret where the edit left it; as the session's default and as the
 * worker runs it. */
/* Home and End beside an inline picture (litryn_native_edit_line_edge), whose target is its own:
 * from every stop of the row's line, Home and End land at the written logical places, past a
 * picture last or first on the line, by a paragraph's end or by a soft wrap, or in its middle.
 * Then one key there: Backspace at End, Delete at Home or Z typed at End, exact bytes, equal to
 * cold, Undo and Redo; then the line's whole range deleted, as Shift+Home or Shift+End and
 * Backspace leave it. As the session's default and as the worker runs it (whose index answers
 * no movement queries: its edges are read from the stops). */
static bool line_edges_beside_pictures(void)
{
#define LP_HEAD \
    "\\style(b,leading:15pt)\n\\style(w,hyphenate:false)\n\\document(style:w)\n" \
    "\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in,height:0.25in)}\n" \
    "\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define LP_PICTURE "\\group(width:0.25in,height:0.25in){\\mark}"
#define LP_TURNED \
    LP_HEAD "\\table{\\row(min-height:1in){\\cell(rotation:90deg){Lead \\(x\\)} | " \
            "\\cell(rotation:270deg){\\(y\\) tail}}}}\n"

    enum
    {
        LP_BACKSPACE,
        LP_DELETE,
        LP_TYPE,
        LP_NONE
    };

    static const struct
    {
        const char *source;
        size_t line, home, end; /* The line and its first and last logical positions. */
        int key;
        const char *keyed;  /* The bytes after that key. */
        const char *ranged; /* After deleting the line's whole range (Shift+Home or End, then
                             * Backspace): a story's only text leaves its braces empty, a
                             * paragraph's among others its empty paragraph (EDITING "The general
                             * edit"); NULL where that refuses with the bytes kept. */
    } rows[] = {
        /* Last in its paragraph, after a space and directly after the text. */
        {LP_HEAD "Lead tail " LP_PICTURE "}\n", 0, 0, 13, LP_BACKSPACE,
         LP_HEAD "Lead tail\\space}\n", LP_HEAD "}\n"},
        {LP_HEAD "Lead tail" LP_PICTURE "\n\nNext}\n", 0, 0, 12, LP_BACKSPACE,
         LP_HEAD "Lead tail\n\nNext}\n", LP_HEAD "\\blankline\n\nNext}\n"},
        /* Last on its line by a written line break. */
        {LP_HEAD "Lead " LP_PICTURE "\\newline()Next}\n", 0, 0, 8, LP_BACKSPACE,
         LP_HEAD "Lead\\space\\newline()Next}\n", LP_HEAD "\\newline()Next}\n"},
        /* First and last on a line ended by a written line break (the journey's). */
        {LP_HEAD LP_PICTURE " Lead " LP_PICTURE "\\newline()Next}\n", 0, 0, 12, LP_DELETE,
         LP_HEAD "\\space()Lead " LP_PICTURE "\\newline()Next}\n", LP_HEAD "\\newline()Next}\n"},
        /* First in its paragraph. */
        {LP_HEAD LP_PICTURE " Lead}\n", 0, 0, 8, LP_DELETE, LP_HEAD "\\space()Lead}\n",
         LP_HEAD "}\n"},
        /* In the middle of the line: three line records, one line. */
        {LP_HEAD "Lead " LP_PICTURE " tail}\n", 0, 0, 13, LP_BACKSPACE,
         LP_HEAD "Lead " LP_PICTURE " tai}\n", LP_HEAD "}\n"},
        /* Last on its line by a soft wrap, the text going on after it: End lands after the space
         * the wrap hangs after it, at the line's end, and typing there writes at the next line's
         * start (EDITING "Keyboard navigation"). */
        {LP_HEAD "Lead tail words over the " LP_PICTURE " extraordinarily long words follow}\n", 0,
         0, 29, LP_TYPE,
         LP_HEAD "Lead tail words over the " LP_PICTURE " Zextraordinarily long words follow}\n",
         LP_HEAD "extraordinarily long words follow}\n"},
        /* First on its line by a soft wrap: Home on the second line lands before it; Delete
         * there removes it alone, the space after it staying as `\\space`. That line's End is
         * after the space its own wrap hangs. */
        {LP_HEAD "Lead tail words over the measure " LP_PICTURE
                 " more words after it, wrapped onto the next line}\n",
         1, 33, 66, LP_DELETE,
         LP_HEAD "Lead tail words over the measure \\space()more words after it, wrapped onto the "
                 "next line}\n",
         LP_HEAD "Lead tail words over the measure onto the next line}\n"},
        /* Inline maths, its own target too: last and first in its paragraph. */
        {LP_HEAD "Lead tail \\(x+y\\)}\n", 0, 0, 19, LP_BACKSPACE, LP_HEAD "Lead tail\\space}\n",
         LP_HEAD "}\n"},
        {LP_HEAD "\\(x+y\\) Lead}\n", 0, 0, 14, LP_DELETE, LP_HEAD "\\space()Lead}\n",
         LP_HEAD "}\n"},
        /* Last on a cell's line turned a quarter, first on one turned three quarters: Home and
         * End only, each cell's line its own. */
        {LP_TURNED, 0, 0, 8, LP_NONE, NULL, NULL},
        {LP_TURNED, 1, 8, 16, LP_NONE, NULL, NULL},
    };

    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2041, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            size_t first = SIZE_MAX, last = SIZE_MAX, checked = 0;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                        LITRYN_OK ||
                    stop.line != rows[row].line)
                    continue;
                if (stop.logical == rows[row].home && !stop.after)
                    first = i;
                if (stop.logical == rows[row].end && stop.after)
                    last = i;
                if (mode)
                    continue;
                litryn_native_edit_hit home, end;
                CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, false,
                                                   &home) == LITRYN_OK &&
                      home.outcome == LITRYN_NATIVE_EDIT_CARET &&
                      home.stop.logical == rows[row].home && !home.stop.after &&
                      home.stop.line == rows[row].line);
                CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, i, true,
                                                   &end) == LITRYN_OK &&
                      end.outcome == LITRYN_NATIVE_EDIT_CARET &&
                      end.stop.logical == rows[row].end && end.stop.after &&
                      end.stop.line == rows[row].line);
                ++checked;
            }
            CHECK((mode || checked >= 4) && first != SIZE_MAX && last != SIZE_MAX);
            if (rows[row].key == LP_NONE)
            {
                litryn_native_edit_cell cell;
                CHECK(litryn_native_edit_read_cell(snap.interaction, first / 2, &cell) ==
                          LITRYN_OK &&
                      cell.bent);
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
                continue;
            }
            const size_t from = rows[row].key == LP_DELETE ? first : last;
            litryn_native_edit_stop at;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, from, &at) ==
                  LITRYN_OK);
            const litryn_live_edit_target caret = {.epoch = snap.epoch,
                                                   .generation = snap.generation,
                                                   .revision = snap.revision,
                                                   .attempt = snap.attempt,
                                                   .publication = snap.publication,
                                                   .evaluation = geometry.identity.evaluation,
                                                   .resources = geometry.identity.resources,
                                                   .target = at.target,
                                                   .anchor = from,
                                                   .focus = from};
            if (rows[row].key == LP_TYPE)
            {
                const litryn_editor_command c = {.sequence = 1,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                 .target = caret,
                                                 .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                                 .text = "Z",
                                                 .length = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            else
            {
                bool committed = false;
                CHECK(key_delete(session, caret, rows[row].key == LP_DELETE, 1, &committed) &&
                      committed);
            }
            CHECK(bytes_are(session, rows[row].keyed));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            CHECK(undo_step(session, 2, false, &report) && bytes_are(session, rows[row].source));
            CHECK(undo_step(session, 3, true, &report) && bytes_are(session, rows[row].keyed));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* The line's whole range, from its Home to its End, its picture in it: a selection
             * across targets, deleted as one where text is left beside it; a whole paragraph
             * holding a picture refuses. */
            CHECK(undo_step(session, 4, false, &report) && bytes_are(session, rows[row].source));
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            first = last = SIZE_MAX;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                        LITRYN_OK &&
                    stop.line == rows[row].line)
                {
                    first = stop.logical == rows[row].home && !stop.after ? i : first;
                    last = stop.logical == rows[row].end && stop.after ? i : last;
                }
            }
            CHECK(first != SIZE_MAX && last != SIZE_MAX &&
                  litryn_native_edit_stop_get(snap.interaction, geometry.identity, first, &at) ==
                      LITRYN_OK);
            const litryn_editor_command range = {
                .sequence = 5,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                .target = {.epoch = snap.epoch,
                           .generation = snap.generation,
                           .revision = snap.revision,
                           .attempt = snap.attempt,
                           .publication = snap.publication,
                           .evaluation = geometry.identity.evaluation,
                           .resources = geometry.identity.resources,
                           .target = at.target,
                           .anchor = first,
                           .focus = last},
                .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
            litryn_editor_receipt ranged;
            CHECK(litryn_editor_session_execute(session, &range, &ranged) == LITRYN_OK);
            CHECK((ranged.status == LITRYN_OK && ranged.update.committed) ==
                  (rows[row].ranged != NULL));
            CHECK(bytes_are(session, rows[row].ranged ? rows[row].ranged : rows[row].source));
            if (rows[row].ranged)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, 6, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef LP_HEAD
#undef LP_PICTURE
#undef LP_TURNED
    puts("PASS Home and End reach past an inline picture or maths last or first on a line, by a "
         "paragraph's end, a soft wrap or a line break, in a turned cell, and across one in its "
         "middle; Backspace, Delete and "
         "typing there, Undo and Redo, as the session's default and as the worker runs it");
    return true;
}

/* The stop End takes from CARET's stop (*caret is moved there): its line's greatest logical
 * position, its end affinity, read from the stops; `queried` also checks that
 * litryn_native_edit_line_edge answers the same (the worker's index answers no movement
 * queries). */
static bool line_end_stop(litryn_editor_session *session, litryn_live_edit_target *caret,
                          bool queried)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop from;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret->anchor, &from) ==
              LITRYN_OK);
    size_t best = SIZE_MAX, logical = 0;
    litryn_native_edit_stop found = {0};
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.line == from.line && stop.after && (best == SIZE_MAX || stop.logical > logical))
        {
            best = i;
            logical = stop.logical;
            found = stop;
        }
    }
    CHECK(best != SIZE_MAX);
    if (queried)
    {
        litryn_native_edit_hit end;
        CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, caret->anchor, true,
                                           &end) == LITRYN_OK &&
              end.outcome == LITRYN_NATIVE_EDIT_CARET && end.stop.logical == logical &&
              end.stop.after);
    }
    caret->target = found.target;
    caret->anchor = caret->focus = best;
    return true;
}

/* Typing at an inline picture's or maths's end where no Text is beside it
 * (litryn_authored_anchored_type_plan): End after one last in its paragraph, Home before one first
 * in it, or a stop between it and a scope or another object. The typed text is written at that end
 * of the construct, a Text there, the caret after it, and the next key types after that; exact
 * bytes, equal to cold, one Undo step each, Undo and Redo. Edge spaces are explicit; `|` in a row's
 * body is `\\|` and Enter in a cell a typed line break; a pasted line break is `\\newline()`; a
 * literal opener after the construct, a comment opened at a line's start, and Enter outside a
 * cell refuse with the bytes kept. Then a selection from another line to the line's end past a
 * picture (as Shift+End or a drag makes it) is deleted as one. As the session's default and as
 * the worker runs it. */
static bool typing_beside_edge_objects(void)
{
#define TO_HEAD \
    "\\style(b,leading:15pt)\n\\artwork(mark){\\rectangle(x:0in,y:0in,width:0.25in," \
    "height:0.25in)}\n\\paginate(s,width:3in,height:3in,margin:0.25in){"
#define TO_PICTURE "\\group(width:0.25in,height:0.25in){\\mark}"
#define TO_LAST TO_HEAD "Lead tail " TO_PICTURE "}\n"
#define TO_CELL TO_HEAD "\\table{\\row{a \\(x\\) | b}}}\n"
#define TO_LONG \
    "words words words words words words words words words words words words words words words " \
    "words words words words words words words words words words words words words words words " \
    "words words words words words words words words words words words words words words words " \
    "words words words words words words words words words words words words words words last"

    enum
    {
        TO_HOME, /* The stop at the line's start: before an object first in its paragraph. */
        TO_END,  /* End from there: after an object last on its line. */
        TO_AT    /* The stop (at, after). */
    };

    static const struct
    {
        const char *source;
        int edge;
        size_t at;
        bool after;
        bool enter;
        const char *text;
        const char *expected; /* NULL: refused, the bytes kept. */
        const char *second;   /* After "a" typed at the caret it left; NULL: not typed. */
    } rows[] = {
        /* Last in its paragraph, after a space and directly after the text, before a space layout
         * suppresses; then maths. */
        {TO_LAST, TO_END, 0, false, false, "Z", TO_HEAD "Lead tail " TO_PICTURE "Z}\n",
         TO_HEAD "Lead tail " TO_PICTURE "Za}\n"},
        {TO_HEAD "Lead tail" TO_PICTURE "\n\nNext}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead tail" TO_PICTURE "Z\n\nNext}\n",
         TO_HEAD "Lead tail" TO_PICTURE "Za\n\nNext}\n"},
        {TO_HEAD "Lead tail " TO_PICTURE " }\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead tail " TO_PICTURE "Z }\n", TO_HEAD "Lead tail " TO_PICTURE "Za }\n"},
        {TO_HEAD "Lead tail \\(x+y\\)}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead tail \\(x+y\\)Z}\n", TO_HEAD "Lead tail \\(x+y\\)Za}\n"},
        /* First in its paragraph; then maths, and a paragraph starting a line. */
        {TO_HEAD TO_PICTURE " Lead}\n", TO_HOME, 0, false, false, "Z",
         TO_HEAD "Z" TO_PICTURE " Lead}\n", TO_HEAD "Za" TO_PICTURE " Lead}\n"},
        {TO_HEAD "\\(x+y\\) Lead}\n", TO_HOME, 0, false, false, "Z", TO_HEAD "Z\\(x+y\\) Lead}\n",
         TO_HEAD "Za\\(x+y\\) Lead}\n"},
        {TO_HEAD "Lead.\n\n" TO_PICTURE " tail}\n", TO_AT, 5, false, false, "Z",
         TO_HEAD "Lead.\n\nZ" TO_PICTURE " tail}\n", NULL},
        /* A space alone at the paragraph's edge is explicit; a word with spaces about it. */
        {TO_LAST, TO_END, 0, false, false, " ", TO_HEAD "Lead tail " TO_PICTURE "\\space}\n", NULL},
        {TO_HEAD TO_PICTURE " Lead}\n", TO_HOME, 0, false, false, " ",
         TO_HEAD "\\space" TO_PICTURE " Lead}\n", NULL},
        {TO_LAST, TO_END, 0, false, false, " more ",
         TO_HEAD "Lead tail " TO_PICTURE " more\\space}\n", NULL},
        /* Last in a scope's body and in a block's. */
        {TO_HEAD "Lead \\strong{bold " TO_PICTURE "}}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "Lead \\strong{bold " TO_PICTURE "Z}}\n", NULL},
        {TO_HEAD "\\block{Lead " TO_PICTURE "}}\n", TO_END, 0, false, false, "Z",
         TO_HEAD "\\block{Lead " TO_PICTURE "Z}}\n", TO_HEAD "\\block{Lead " TO_PICTURE "Za}}\n"},
        /* Beside a scope and between two objects: "Lead " 0-4, the first object 5-7. */
        {TO_HEAD "Lead " TO_PICTURE "\\strong{a}}\n", TO_AT, 8, true, false, "Z",
         TO_HEAD "Lead " TO_PICTURE "Z\\strong{a}}\n", NULL},
        {TO_HEAD "Lead " TO_PICTURE TO_PICTURE "}\n", TO_AT, 8, true, false, "Z",
         TO_HEAD "Lead " TO_PICTURE "Z" TO_PICTURE "}\n", NULL},
        /* Maths last in a row's cell: `|` typed there is the cell's text; Enter a line break. */
        {TO_CELL, TO_END, 0, false, false, "|", TO_HEAD "\\table{\\row{a \\(x\\)\\| | b}}}\n",
         NULL},
        {TO_CELL, TO_END, 0, false, true, NULL, TO_HEAD "\\table{\\row{a \\(x\\)\\newline | b}}}\n",
         NULL},
        /* Pasted: a line break, hyphens mid-line, a literal opener after the construct, which has
         * its body and takes no more; hyphens at a line's start take a backslash where a space
         * follows, without which they open a comment. */
        {TO_LAST, TO_END, 0, false, false, "one\ntwo",
         TO_HEAD "Lead tail " TO_PICTURE "one\\newline()two}\n", NULL},
        {TO_LAST, TO_END, 0, false, false, "--", TO_HEAD "Lead tail " TO_PICTURE "--}\n", NULL},
        {TO_LAST, TO_END, 0, false, false, "[[x]]", TO_HEAD "Lead tail " TO_PICTURE "[[x]]}\n",
         TO_HEAD "Lead tail " TO_PICTURE "[[x]]a}\n"},
        {TO_HEAD "Lead.\n\n" TO_PICTURE " tail}\n", TO_AT, 5, false, false, "-- x",
         TO_HEAD "Lead.\n\n\\-- x" TO_PICTURE " tail}\n", NULL},
        {TO_HEAD "Lead.\n\n" TO_PICTURE " tail}\n", TO_AT, 5, false, false, "--x",
         TO_HEAD "Lead.\n\n--x" TO_PICTURE " tail}\n", NULL},
        /* Maths in a collected endnote: "A" and its mark 0-5, the note's "see " 6-9, the maths
         * 10-12; last in the note's body, and with the note's text after it. */
        {TO_HEAD "A\\endnote{see \\(x\\)} b.\n\n\\endnotes}\n", TO_AT, 13, true, false, "Z",
         TO_HEAD "A\\endnote{see \\(x\\)Z} b.\n\n\\endnotes}\n",
         TO_HEAD "A\\endnote{see \\(x\\)Za} b.\n\n\\endnotes}\n"},
        {TO_HEAD "A\\endnote{see \\(x\\) more} b.\n\n\\endnotes}\n", TO_AT, 13, true, false, "Z",
         TO_HEAD "A\\endnote{see \\(x\\)Z more} b.\n\n\\endnotes}\n",
         TO_HEAD "A\\endnote{see \\(x\\)Za more} b.\n\n\\endnotes}\n"},
        /* A paste longer than the planner's local buffer. */
        {TO_LAST, TO_END, 0, false, false, TO_LONG, TO_HEAD "Lead tail " TO_PICTURE TO_LONG "}\n",
         NULL},
        /* Enter there outside a cell writes a paragraph after the object's. */
        {TO_LAST, TO_END, 0, false, true, NULL,
         TO_HEAD "Lead tail " TO_PICTURE "\n\n\\blankline}\n", NULL},
    };

    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2042, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target at;
            CHECK(stop_target(session, rows[row].edge == TO_AT ? rows[row].at : 0,
                              rows[row].edge == TO_AT && rows[row].after, &at));
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            if (rows[row].edge == TO_END)
            {
                /* The stop End takes there: after the object, its own target. */
                litryn_native_edit_stop from;
                CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, at.anchor,
                                                  &from) == LITRYN_OK);
                CHECK(line_end_stop(session, &at, !mode) && at.target != from.target);
            }
            litryn_native_edit_stop stop;
            CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, at.anchor,
                                              &stop) == LITRYN_OK);
            const litryn_editor_command c = {
                .sequence = 1,
                .revision = litryn_editor_session_state(session).revision,
                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                .target = at,
                .action = rows[row].enter ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                          : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                .text = rows[row].text,
                .length = rows[row].text ? strlen(rows[row].text) : 0};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
            if (committed != (rows[row].expected != NULL))
            {
                size_t written = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &written);
                fprintf(stderr, "typing beside edge objects: row %zu %s: %.*s\n", row,
                        committed ? "committed" : "refused", (int)written, (const char *)bytes);
            }
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (!committed)
            {
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
                continue;
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* The caret after the typed text, the object's stop it was typed at moved past it. */
            if (rows[row].text && !strchr(rows[row].text, '\n'))
            {
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != stop.logical + strlen(rows[row].text))
                    fprintf(stderr, "typing beside edge objects: row %zu caret %zu\n", row, caret);
                CHECK(caret == stop.logical + strlen(rows[row].text));
            }
            size_t sequence = 2;
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, rows[row].source));
            CHECK(undo_step(session, sequence++, true, &report) &&
                  bytes_are(session, rows[row].expected));
            if (rows[row].second)
            {
                litryn_live_edit_target next;
                /* The next key goes where the edit itself left the caret: undone, typed again
                 * from the same stop, then "a" at the caret it leaves. */
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(stop_target(session, rows[row].edge == TO_AT ? rows[row].at : 0,
                                  rows[row].edge == TO_AT && rows[row].after, &next));
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                if (rows[row].edge == TO_END)
                {
                    CHECK(line_end_stop(session, &next, !mode));
                }
                litryn_editor_command first = c;
                first.sequence = sequence++;
                first.revision = litryn_editor_session_state(session).revision;
                first.target = next;
                CHECK(litryn_editor_session_execute(session, &first, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                CHECK(settled_caret(session, &next));
                const litryn_editor_command again = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                    .target = next,
                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                    .text = "a",
                    .length = 1};
                CHECK(litryn_editor_session_execute(session, &again, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, rows[row].second));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, rows[row].expected));
            }
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, rows[row].source));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    /* A selection from the paragraph's first line to the end of its last, where a picture ends it
     * (Shift+End with the anchor on another line, as a drag there makes): deleted as one, the
     * text before it kept. */
    for (int mode = 0; mode < 2; ++mode)
    {
        static const char wrapped[] =
            TO_HEAD "Lead tail words over the measure and more words after it " TO_PICTURE "}\n";
        litryn_live_native_policy worker = worker_policy(false);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2043, &policy,
                                                      wrapped, sizeof(wrapped) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target anchor, focus;
        CHECK(stop_target(session, 2, false, &anchor));
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        size_t last = 0;
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                    LITRYN_OK &&
                stop.line > last)
            {
                last = stop.line;
                focus = anchor;
                focus.target = stop.target;
                focus.anchor = focus.focus = i;
            }
        }
        CHECK(last > 0 && line_end_stop(session, &focus, !mode) && focus.target != anchor.target);
        anchor.focus = focus.anchor;
        const litryn_editor_command range = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = anchor,
                                             .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &range, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, TO_HEAD "Le}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, wrapped));
        CHECK(undo_step(session, 3, true, &report) && bytes_are(session, TO_HEAD "Le}\n"));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
#undef TO_HEAD
#undef TO_PICTURE
#undef TO_LAST
#undef TO_CELL
#undef TO_LONG
    puts("PASS typing after an inline picture or maths last in its paragraph, before one first in "
         "it, beside a scope or another object, in a scope's, a block's and a cell's body, writes "
         "a Text there, the next key after it, Undo and Redo, as the session's default and as the "
         "worker runs it, equal to cold");
    return true;
}

/* Enter over a selection in one paragraph beside structure, in a \block's body as in root text
 * (Outstanding 8): beside a heading, a list, a table, a nested block, a figure and a paragraph
 * holding a note, the selection inside a paragraph, at its start, at its end and all of it (two
 * persistent blanks), each kept structure's text as it was, equal to cold, one Undo step, Undo
 * and Redo exact, the caret at the later paragraph's start; as the session's default and as the
 * worker runs it. Enter over a selection in a paragraph holding a note's mark keeps the mark whole
 * on its side. Enter in a heading's or an item's own text is enter_in_container's. */
static bool enter_beside_structure(void)
{
#define EB "\\paginate(text){"
#define EB_FIGURE(first) \
    "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\paginate(s){\\block{" first "\n\n\\figure{\\group(width:1in,height:0.5in,alt:\"x\"){" \
    "\\mark}\n\\caption{cap}}\n\ncd}}\n"

    static const struct
    {
        const char *source;
        size_t from, to;      /* Logical: from's before side to to's after side. */
        const char *expected; /* NULL: refused. */
        size_t caret;
    } rows[] = {
        /* Logical: Head 0-3, "ab cd" 4-8, "ef" 9-10. */
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 5, 8,
         EB "\\block{\\heading{Head}\n\na\n\nd\n\nef}}\n", 5},
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 4, 6,
         EB "\\block{\\heading{Head}\n\n\\blankline\n\n\\space()cd\n\nef}}\n", 4},
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 8, 9,
         EB "\\block{\\heading{Head}\n\nab c\n\n\\blankline\n\nef}}\n", 8},
        {EB "\\block{\\heading{Head}\n\nab cd\n\nef}}\n", 4, 9,
         EB "\\block{\\heading{Head}\n\n\\blankline\n\n\\blankline\n\nef}}\n", 4},
        {EB "\\heading{Head}\n\nab cd\n\nef}\n", 5, 8, EB "\\heading{Head}\n\na\n\nd\n\nef}\n", 5},
        /* The item's marker and "A" 0-3, "ab cd" 4-8. */
        {EB "\\block{\\list{\\item{A}}\n\nab cd\n\nef}}\n", 5, 8,
         EB "\\block{\\list{\\item{A}}\n\na\n\nd\n\nef}}\n", 5},
        {EB "\\list{\\item{A}}\n\nab cd}\n", 5, 8, EB "\\list{\\item{A}}\n\na\n\nd}\n", 5},
        /* The cells 0-1 and 1-2, "ab cd" 2-6. */
        {EB "\\block{\\table{\\row{x|y}}\n\nab cd\n\nef}}\n", 3, 6,
         EB "\\block{\\table{\\row{x|y}}\n\na\n\nd\n\nef}}\n", 3},
        /* "ab cd" 0-4, the nested block's "xy" 5-6. */
        {EB "\\block{ab cd\n\n\\block{xy}}}\n", 1, 4, EB "\\block{a\n\nd\n\n\\block{xy}}}\n", 1},
        /* "ab" and the note's mark, "cd ef" from 3. */
        {EB "\\block{ab\\footnote{N}\n\ncd ef}}\n", 4, 7,
         EB "\\block{ab\\footnote{N}\n\nc\n\nf}}\n", 4},
        {EB "ab\\footnote{N}\n\ncd ef}\n", 4, 7, EB "ab\\footnote{N}\n\nc\n\nf}\n", 4},
        /* "ab cd" 0-4 before a figure. */
        {EB_FIGURE("ab cd"), 1, 4, EB_FIGURE("a\n\nd"), 1},
        /* "ab" and the mark 0-2, " cd" 3-5: the mark is one atom of its paragraph's flow. */
        {EB "\\block{ab\\footnote{N} cd\n\nef}}\n", 3, 5,
         EB "\\block{ab\\footnote{N}\n\nd\n\nef}}\n", 3},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2034, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, NULL, true, 1,
                             &committed));
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "enter beside structure: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (committed)
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != rows[row].caret)
                    fprintf(stderr, "enter beside structure: row %zu caret %zu\n", row, caret);
                CHECK(caret == rows[row].caret);
                CHECK(undo_step(session, 2, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(undo_step(session, 3, true, &report) &&
                      bytes_are(session, rows[row].expected));
                CHECK(undo_step(session, 4, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef EB
#undef EB_FIGURE
    puts("PASS Enter over a selection beside a heading, a list, a table, a nested block, a "
         "figure and a note's paragraph, in a block's body and in root text, as the session's "
         "default and as "
         "the worker runs it, equal to cold");
    return true;
}

/* A typed Source edit, as the host sends it: `text` over [from, to) of the projection, in typing
 * run `typing` (0: not typed). */
static bool source_typed(litryn_editor_session *s, litryn_u64 *sequence, size_t from, size_t to,
                         const char *text, litryn_u64 typing)
{
    const litryn_editor_source_change change = {from, to, text, strlen(text)};
    litryn_editor_command c = {.sequence = ++*sequence,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &change,
                               .count = 1,
                               .typing = typing};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* Undo pressed until nothing is left to undo: the bytes after each press, joined by '|'. */
static bool undo_all(litryn_editor_session *s, litryn_u64 *sequence, char *out, size_t capacity)
{
    size_t at = 0;
    out[0] = 0;
    while (litryn_editor_session_history(s).cursor)
    {
        litryn_editor_command c = {.sequence = ++*sequence,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        CHECK(at + length + 2 < capacity);
        memcpy(out + at, bytes, length);
        at += length;
        out[at++] = '|';
        out[at] = 0;
    }
    return true;
}

/* Spaces typed wherever the caret stands: each shows, the caret past it, and a word typed after
 * them has an ordinary space before it, as a person writes one, wherever that would show (EDITING
 * "Literal spaces"), the space and the word one Undo step. Key by key the bytes are those of the
 * same text typed at once. */
static bool typed_spaces(void)
{
    /* The caret at `^`; `between`, what the first of two Undo steps leaves, or none. */
    static const struct
    {
        const char *source, *typed, *written, *between;
    } rows[] = {
        /* At an empty paragraph the first letter opens the run, including when its
         * source needs new line endings on either side. */
        {"^\\blankline", "Word", "Word", NULL},
        {"One ^\\blankline Three", "Two", "One\n\nTwo\n\nThree", NULL},
        {"\\strong{One} ^\\blankline Three", "Word", "\\strong{One}\n\nWord\n\nThree", NULL},
        {"\\quote{\n  ^\\blankline\n}", "Two words", "\\quote{\n  Two words\n}",
         "\\quote{\n  Two\\space\n}"},
        {"One^", " two", "One two", NULL},
        {"One^", " two three", "One two three", "One two\\space"},
        {"One^", "  two", "One \\space()two", NULL},
        {"One^ two", " new", "One new two", NULL},
        {"One ^two", " new", "One \\space()newtwo", NULL},
        {"One^\\newline two", " x", "One x\\newline two", NULL},
        {"One\\newline()^two", " x", "One\\newline()\\space()xtwo", NULL},
        {"One\\tab()^two", " x", "One\\tab()\\space()xtwo", NULL},
        /* Beside formats, whose text is the paragraph's. */
        {"\\strong{One}^ two", " x", "\\strong{One} x two", NULL},
        {"\\strong{One }^two", " x", "\\strong{One }\\space()xtwo", NULL},
        {"One^\\strong{ two}", " x", "One x\\strong{ two}", NULL},
        {"\\format(font-size: 20pt){One }^two", " x",
         "\\format(font-size: 20pt){One }\\space()xtwo", NULL},
        {"One^\\format(font-size: 20pt){ two}", " x", "One x\\format(font-size: 20pt){ two}", NULL},
        {"One^\\color(red){\\emph{ two}}", " x", "One x\\color(red){\\emph{ two}}", NULL},
        {"One\\format(font-size: 20pt){^two}", " x", "One\\format(font-size: 20pt){ xtwo}", NULL},
        {"\\format(font-size: 20pt){^One}", " x", "\\format(font-size: 20pt){\\space()xOne}", NULL},
        {"\\link(\"https://x\"){One^} two", " x", "\\link(\"https://x\"){One x} two", NULL},
        /* Beside what shows as a word does. */
        {"One\\verb{two}\\strong{^three}", " x", "One\\verb{two}\\strong{ xthree}", NULL},
        /* In bodies written on one line, beside other text on it. */
        {"\\list{\\item{One}\\item{^Two}}", " x", "\\list{\\item{One}\\item{\\space()xTwo}}", NULL},
        {"\\list{\\item{One^}\\item{Two}}", " x", "\\list{\\item{One x}\\item{Two}}", NULL},
        {"\\list{\\item{One}\\item{\\strong{^Two}}}", " x",
         "\\list{\\item{One}\\item{\\strong{\\space()xTwo}}}", NULL},
        {"One\\quote{^Two}Three", " x", "One\\quote{\\space()xTwo}Three", NULL},
        {"One\\quote{Two^}Three", " x", "One\\quote{Two x}Three", NULL},
        {"One\\block{^Two}Three", " x", "One\\block{\\space()xTwo}Three", NULL},
        {"One\\block{Two^}Three", " x", "One\\block{Two x}Three", NULL},
        {"One\\heading{Two^}Three", " x", "One\\heading{Two x}Three", NULL},
        {"\\title{One}\\author{^Two}", " x", "\\title{One}\\author{\\space()xTwo}", NULL},
        {"\\table{\\row{One | \\cell{^Two}}}", " x", "\\table{\\row{One | \\cell{\\space()xTwo}}}",
         NULL},
        {"\\table{\\row{One^ | Two}}", " x", "\\table{\\row{One x | Two}}", NULL},
    };

    for (size_t k = 0; k < 2 * (sizeof(rows) / sizeof(*rows)); ++k)
    {
        const size_t row = k / 2;
        const bool at_once = k % 2;
        case_line = (int)row;
        const char *const mark = strchr(rows[row].source, '^');
        char source[256], written[256], states[1024], undone[1024] = "";
        CHECK(mark);
        snprintf(source, sizeof(source), "\\paginate(s){%.*s%s}\n", (int)(mark - rows[row].source),
                 rows[row].source, mark + 1);
        snprintf(written, sizeof(written), "\\paginate(s){%s}\n", rows[row].written);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *s;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2140 + k,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(byte_stop(s, (size_t)(mark - rows[row].source) + 13, &caret));
        litryn_u64 sequence = 0;
        const size_t length = strlen(rows[row].typed);
        size_t before = 0;
        for (size_t at = 0; at < length; at += at_once ? length : 1)
        {
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = rows[row].typed + at,
                                       .length = at_once ? length : 1,
                                       .typing = 11};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
            size_t after;
            CHECK(settled_caret(s, &caret) && caret_logical(s, &after));
            CHECK(!at || after == before + 1);
            before = after;
        }
        if (!bytes_are(s, written))
        {
            size_t have;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &have);
            fprintf(stderr, "typed spaces row %zu%s: %.*s", row, at_once ? " at once" : "",
                    (int)have, (const char *)bytes);
        }
        CHECK(bytes_are(s, written));
        CHECK(litryn_editor_session_history(s).steps == (rows[row].between ? 2u : 1u));
        if (!at_once && rows[row].between)
        {
            snprintf(undone, sizeof(undone), "\\paginate(s){%s}\n|", rows[row].between);
        }
        CHECK(undo_all(s, &sequence, states, sizeof(states)));
        const size_t told = strlen(states), last = strlen(source) + 1;
        CHECK(told >= last && !memcmp(states + told - last, source, last - 1) &&
              (at_once || (told - last == strlen(undone) && !memcmp(states, undone, told - last))));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a typed space shows wherever the caret stands, and the word after it has an "
         "ordinary one before it, in one Undo step");
    return true;
}

/* Typing and Undo (EDITOR_APP "Typing and Undo", the coordinator's ruling of 7 December): typed
 * insertions of one run, each starting where the last ended, are one Undo step until a word
 * ends: a space or punctuation after a letter joins the step and the next letter opens one.
 * Sent key by key, at once or in any batches, the steps are the same; the first key over a
 * selection opens the run, so one Undo restores the selected word; another run (a caret move), an
 * untyped edit (a paste), an Undo, Enter or a deletion closes the step. An allocation failing
 * at each point of a joining key leaves bytes, revision and history as they were. Typed on the
 * page alike, key by key or at once. */
static bool typing_undo_steps(void)
{
    static const char start[] = "\\paginate(s){A}\n";
    static const char *const batches[][9] = {
        {"h", "e", "l", "l", "o", " ", "w", "o", "r"}, /* Then one key at a time, below. */
        {"hello world. ok"},
        {"hel", "lo ", "wor", "ld.", " ok"},
        {"hello w", "orld. ok"},
        {"hello", " ", "world", ".", " ", "ok"},
    };
    char expected[512] = {0};
    for (size_t mode = 0; mode < sizeof(batches) / sizeof(*batches); ++mode)
    {
        case_line = (int)mode;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2100 + mode,
                                                      &policy, start, strlen(start), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_u64 sequence = 0;
        size_t at = 14;
        const char *text = "hello world. ok";
        size_t sent = 0;
        for (size_t k = 0; k < 9 && batches[mode][k]; ++k)
        {
            CHECK(source_typed(s, &sequence, at, at, batches[mode][k], 7));
            at += strlen(batches[mode][k]);
            sent += strlen(batches[mode][k]);
        }
        for (; sent < strlen(text); ++sent, ++at)
        {
            const char key[2] = {text[sent], 0};
            CHECK(source_typed(s, &sequence, at, at, key, 7));
        }
        CHECK(bytes_are(s, "\\paginate(s){Ahello world. ok}\n"));
        CHECK(litryn_editor_session_history(s).steps == 3);
        char states[512];
        CHECK(undo_all(s, &sequence, states, sizeof(states)));
        if (!mode)
        {
            CHECK(!strcmp(states, "\\paginate(s){Ahello world. }\n|\\paginate(s){Ahello }\n|"
                                  "\\paginate(s){A}\n|"));
            memcpy(expected, states, strlen(states) + 1);
        }
        if (strcmp(states, expected))
            fprintf(stderr, "typing mode %zu: %s\n", mode, states);
        CHECK(!strcmp(states, expected));
        /* Redo brings each step back. */
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_REDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(s, "\\paginate(s){Ahello world. ok}\n"));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count);
    }

    /* Over a selection, key by key and at once; then what closes a step. */
    static const char said[] = "\\paginate(s){Say outside now.}\n"; /* "outside" 17-24. */
    for (size_t mode = 0; mode < 2; ++mode)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *s;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2110 + mode,
                                                      &policy, said, strlen(said), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_u64 sequence = 0;
        if (mode)
        {
            CHECK(source_typed(s, &sequence, 17, 24, "inside", 3));
        }
        else
        {
            CHECK(source_typed(s, &sequence, 17, 24, "i", 3));
            static const char rest[] = "nside";
            for (size_t k = 0; k < 5; ++k)
            {
                const char key[2] = {rest[k], 0};
                CHECK(source_typed(s, &sequence, 18 + k, 18 + k, key, 3));
            }
        }
        CHECK(bytes_are(s, "\\paginate(s){Say inside now.}\n") &&
              litryn_editor_session_history(s).steps == 1);
        /* A replayed key changes nothing; the same sequence with another run is refused. */
        const litryn_editor_source_change last = {22, 22, "e", 1};
        if (!mode)
        {
            litryn_editor_command c = {.sequence = sequence,
                                       .revision = litryn_editor_session_state(s).revision - 1,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &last,
                                       .count = 1,
                                       .typing = 3};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.replayed);
            c.typing = 4;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
            CHECK(litryn_editor_session_history(s).steps == 1);
        }
        /* Another run (a caret moved away and back) is a step of its own. */
        CHECK(source_typed(s, &sequence, 23, 23, "s", 4));
        CHECK(litryn_editor_session_history(s).steps == 2);
        /* A joining key under failing allocations: each refusal changes nothing. */
        const litryn_source_history_info held = litryn_editor_session_history(s);
        const litryn_u64 revision = litryn_editor_session_state(s).revision;
        bool done = false;
        for (size_t fail = 1; !done && fail < 400; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            const litryn_editor_source_change key = {24, 24, "x", 1};
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &key,
                                       .count = 1,
                                       .typing = 4};
            litryn_editor_receipt receipt;
            const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
            memory.fail_on_attempt = 0;
            done = r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed;
            if (!done)
            {
                const litryn_source_history_info now = litryn_editor_session_history(s);
                CHECK(bytes_are(s, "\\paginate(s){Say insides now.}\n") &&
                      litryn_editor_session_state(s).revision == revision &&
                      now.steps == held.steps && now.cursor == held.cursor &&
                      now.content == held.content && now.storage_bytes == held.storage_bytes);
            }
        }
        CHECK(done && bytes_are(s, "\\paginate(s){Say insidesx now.}\n") &&
              litryn_editor_session_history(s).steps == 2);
        /* An untyped edit (a paste) is a step of its own and closes the run. */
        CHECK(source_typed(s, &sequence, 25, 25, "yz", 0));
        CHECK(source_typed(s, &sequence, 27, 27, "w", 4));
        CHECK(litryn_editor_session_history(s).steps == 4);
        /* Undo closes it too: typing after it opens a step, the redo tail dropped. */
        char states[1024];
        litryn_editor_command undo = {.sequence = ++sequence,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(source_typed(s, &sequence, 27, 27, "v", 4));
        CHECK(litryn_editor_session_history(s).steps == 4);
        /* A line break typed closes the step and is not typing. */
        CHECK(source_typed(s, &sequence, 28, 28, "\n", 4));
        CHECK(source_typed(s, &sequence, 29, 29, "u", 4));
        CHECK(litryn_editor_session_history(s).steps == 6);
        CHECK(undo_all(s, &sequence, states, sizeof(states)));
        CHECK(!strcmp(states, "\\paginate(s){Say insidesxyzv\n now.}\n|"
                              "\\paginate(s){Say insidesxyzv now.}\n|"
                              "\\paginate(s){Say insidesxyz now.}\n|"
                              "\\paginate(s){Say insidesx now.}\n|"
                              "\\paginate(s){Say inside now.}\n|"
                              "\\paginate(s){Say outside now.}\n|"));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }

    /* The same two words typed on the page, key by key or at once. The closing brace of
     * formatting chosen at the caret must stay with the first word. A paste and a composition
     * commit send a single untyped insertion, regardless of word boundaries. */
    static const struct
    {
        const char *before, *insert, *after, *between;
        size_t from, to;
        bool strong;
    } words[] = {
        {"ab", "cd ef", "acd efb", "acd b", 1, 1, false},
        {"ab", "cd ef", "a\\strong{cd ef}b", "a\\strong{cd }b", 1, 1, true},
        {"a\\strong{bxc}d", "cd ef", "a\\strong{bcd efc}d", "a\\strong{bcd c}d", 10, 11, false},
        {"ab", "cd ef", "a\\strong{cd ef}b", NULL, 1, 1, true},
        {"ab", "été à", "a\\strong{été à}b", NULL, 1, 1, true},
    };

    for (size_t row = 0; row < sizeof(words) / sizeof(*words); ++row)
    {
        const bool typed = words[row].between != NULL;
        const litryn_editor_typing_format strong = {.kind = LITRYN_EDITOR_TYPING_MARK,
                                                    .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                                    .on = true};
        char page[128], after[128], between[128];
        snprintf(page, sizeof(page), "\\paginate(s){%s}\n", words[row].before);
        snprintf(after, sizeof(after), "\\paginate(s){%s}\n", words[row].after);
        if (typed)
        {
            snprintf(between, sizeof(between), "\\paginate(s){%s}\n", words[row].between);
        }
        for (size_t mode = typed ? 0u : 1u; mode < 2; ++mode)
        {
            case_line = (int)row;
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *s;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2120 + mode,
                                                          &policy, page, strlen(page), NULL, 0,
                                                          NULL, &s) == LITRYN_OK);
            litryn_live_report report;
            litryn_u64 sequence = 0;
            const size_t length = strlen(words[row].insert);
            for (size_t k = 0; k < length; k += mode ? length : 1)
            {
                CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                litryn_live_edit_target caret, last;
                if (k)
                {
                    CHECK(settled_caret(s, &caret));
                }
                else
                {
                    CHECK(byte_stop(s, 13 + words[row].from, &caret) &&
                          byte_stop(s, 13 + words[row].to, &last));
                    caret.focus = last.anchor;
                }
                litryn_editor_command c = {.sequence = ++sequence,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = caret,
                                           .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                           .text = words[row].insert + k,
                                           .length = mode ? length : 1,
                                           .typing = typed ? 9 : 0,
                                           .formats = words[row].strong ? &strong : NULL,
                                           .format_count = words[row].strong ? 1u : 0u};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
            CHECK(bytes_are(s, after) &&
                  litryn_editor_session_history(s).steps == (typed ? 2u : 1u));
            if (typed && words[row].strong)
            {
                /* A Source edit after the page edit carries none of its formatting. */
                CHECK(source_typed(s, &sequence, 13, 13, "up to", 10));
                CHECK(undo_step(s, ++sequence, false, &report) &&
                      bytes_are(s, "\\paginate(s){up a\\strong{cd ef}b}\n"));
                CHECK(undo_step(s, ++sequence, false, &report) && bytes_are(s, after));
            }
            if (typed)
            {
                CHECK(undo_step(s, ++sequence, false, &report) && bytes_are(s, between));
            }
            CHECK(undo_step(s, ++sequence, false, &report) && bytes_are(s, page));
            if (typed)
            {
                CHECK(undo_step(s, ++sequence, true, &report) && bytes_are(s, between));
            }
            CHECK(undo_step(s, ++sequence, true, &report) && bytes_are(s, after));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    }

    /* Backspace and Delete held: a run's deletions, each adjoining the last, are one Undo step,
     * in Source and on the page; typing after them, or deleting after typing, opens a step. */
    {
        static const char held[] = "\\paginate(s){one two three}\n"; /* "three" 21-26. */
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *s;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2130, &policy,
                                                      held, strlen(held), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_u64 sequence = 0;
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(source_typed(s, &sequence, 25 - k, 26 - k, "", 5));
        }
        CHECK(bytes_are(s, "\\paginate(s){one two th}\n") &&
              litryn_editor_session_history(s).steps == 1);
        /* Delete held on "two" in another run, then "x" typed in it, then Delete after it. */
        for (size_t k = 0; k < 2; ++k)
        {
            CHECK(source_typed(s, &sequence, 17, 18, "", 6));
        }
        CHECK(bytes_are(s, "\\paginate(s){one o th}\n") &&
              litryn_editor_session_history(s).steps == 2);
        CHECK(source_typed(s, &sequence, 17, 17, "x", 6));
        CHECK(source_typed(s, &sequence, 18, 19, "", 6));
        CHECK(litryn_editor_session_history(s).steps == 4);
        /* On the page: Backspace three times at the end, each at the relocated caret. */
        litryn_live_report report;
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target caret;
            CHECK(k ? settled_caret(s, &caret) : stop_target(s, 7, true, &caret));
            /* As the page sends it: the range to the adjacent stop, with the key. */
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            litryn_native_edit_hit hit;
            CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor,
                                              false, &hit) == LITRYN_OK &&
                  hit.outcome == LITRYN_NATIVE_EDIT_CARET);
            caret.focus = hit.stop.id;
            litryn_editor_command c = {.sequence = ++sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                       .typing = 10};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
        CHECK(litryn_editor_session_history(s).steps == 5);
        char states[1024];
        CHECK(undo_all(s, &sequence, states, sizeof(states)));
        if (strcmp(states, "\\paginate(s){one x th}\n|\\paginate(s){one xo th}\n|"
                           "\\paginate(s){one o th}\n|\\paginate(s){one two th}\n|"
                           "\\paginate(s){one two three}\n|"))
            fprintf(stderr, "deletion steps: %s\n", states);
        CHECK(!strcmp(states, "\\paginate(s){one x th}\n|\\paginate(s){one xo th}\n|"
                              "\\paginate(s){one o th}\n|\\paginate(s){one two th}\n|"
                              "\\paginate(s){one two three}\n|"));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS typed insertions share Undo steps until a word ends, key by key or at once, and "
         "held deletions one step, in Source and on the page");
    return true;
}

/* The library state of a document with no graph, here a file its book does not include: each file
 * it holds is listed, as one it may need, an image with its facts. */
static bool closure_without_a_graph(void)
{
#if LITRYN_NATIVE_RASTER
    static const char source[] =
        "\\page(p, width: 3in, height: 3in, bleed: 0in){\n"
        "  \\image(\"images/27f45f710ae1d156.png\", x: 1in, y: 1in, width: 1in)\n}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2042, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                               test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "book.litryn", "Book.", 5) == LITRYN_OK &&
          litryn_editor_session_book_context(session, "book.litryn", "part.litryn") == LITRYN_OK);
    const litryn_u64 revision = litryn_editor_session_state(session).revision;
    litryn_publishing_report graph = {0};
    CHECK(litryn_editor_session_publishing(session, revision, &graph) == LITRYN_OK &&
          !graph.result);
    litryn_publishing_report_destroy(&graph);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_library_state(session, revision, true, 1024 * 1024, &json) ==
          LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *at = strstr(json.data, "\"assets\":[{\"path\":\"images/27f45f710ae1d156.png\"");
    CHECK(at && strstr(at, "\"used\":true,\"image\":{\"format\":\"PNG\""));
    litryn_vector_destroy(&json);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
#endif
    puts("PASS a document with no graph lists the files it holds");
    return true;
}

/* A document's located files supplied one by one as the library state names them, after a render
 * in which each stood in (`project_closure.mjs`'s loop, in the session): each file is asked for
 * once, none again after its supply, and the publication then renders with no problem. */
static bool closure_asked_once(void)
{
#if LITRYN_NATIVE_RASTER
    static const char source[] =
        "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n"
        "\\font(\"Tinos\", file: \"fonts/tinos.ttf\")\n"
        "\\style(body, font-family: \"Serif\")\n\\style(other, font-family: \"Tinos\")\n"
        "\\paginate(s, width: 3in, height: 3in, margin: 0.2in){\\block(body){One.}\n\n"
        "\\block(other){Two.}}\n"
        "\\page(p, width: 3in, height: 3in, bleed: 0in){\n"
        "  \\image(\"images/27f45f710ae1d156.png\", x: 1in, y: 1in, width: 1in)\n}\n";
    litryn_vector serif, tinos;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf",
                       &serif));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &tinos));
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2041, &policy, source,
                                                  strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    static const char *const files[] = {"fonts/serif.ttf", "fonts/tinos.ttf",
                                        "images/27f45f710ae1d156.png"};
    bool asked[3] = {false, false, false};
    for (size_t turn = 0;; ++turn)
    {
        litryn_vector json = {0};
        CHECK(litryn_editor_session_library_state(session,
                                                  litryn_editor_session_state(session).revision,
                                                  true, 1024 * 1024, &json) == LITRYN_OK);
        CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
        const char *at = strstr(json.data, "\"unresolved\":[{\"path\":\"");
        size_t which = 3;
        for (size_t f = 0; at && f < 3; ++f)
        {
            const size_t n = strlen(files[f]);
            if (!strncmp(at + 23, files[f], n) && at[23 + n] == '"')
            {
                which = f;
            }
        }
        if (!at)
        {
            litryn_vector_destroy(&json);
            break;
        }
        if (which == 3 || asked[which] || turn >= 3)
        {
            fprintf(stderr, "closure: turn %zu asks %.60s\n", turn, at);
        }
        CHECK(which < 3 && !asked[which] && turn < 3);
        litryn_vector_destroy(&json);
        asked[which] = true;
        const void *bytes = which == 0 ? serif.data : which == 1 ? tinos.data : test_png_bytes;
        const size_t length = which == 0   ? serif.length
                              : which == 1 ? tinos.length
                                           : sizeof(test_png_bytes);
        CHECK(litryn_editor_session_library_supply(session, files[which], bytes, length) ==
              LITRYN_OK);
    }
    CHECK(asked[0] && asked[1] && asked[2]);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_editor_session_destroy(session);
    litryn_vector_destroy(&serif);
    litryn_vector_destroy(&tinos);
    puts("PASS a refused render's located files, supplied as the library state names them, are "
         "each asked for once and then render");
#endif
    return true;
}

/* Backspace and Delete across what Enter's split of a heading or a list item left (EDITING
 * "Enter in a heading or a list item"): Backspace at the start of the text after a split heading,
 * or Delete at the heading's end, joins it back, as it does a heading split in two; an item joins
 * the item before it; Backspace at a heading's start removes the empty paragraph Enter left before
 * it, joins the heading's text to the paragraph or heading before it, the earlier one's kind kept,
 * and at its text's start changes nothing; Backspace on an empty item's
 * caret line removes the item (the only one: the list becomes an empty paragraph, as Enter there).
 * Each equal to cold, one Undo step, Undo and Redo exact, the caret where the next key types; as
 * the session's default and as the worker runs it. */
static bool join_after_split(void)
{
#define EJ "\\paginate(text){"

    static const struct
    {
        const char *source;
        size_t at; /* Logical. */
        bool after, forward;
        const char *expected; /* NULL: the bytes stay as they were. */
        size_t caret;
    } rows[] = {
        {EJ "\\heading{Hel}\n\nlo\n\nab}\n", 3, false, false, EJ "\\heading{Hello}\n\nab}\n", 3},
        {EJ "\\heading{Hel}\n\nlo\n\nab}\n", 3, true, true, EJ "\\heading{Hello}\n\nab}\n", 3},
        /* Backspace at an item's start makes it a paragraph, as Word takes its bullet away; on an
         * empty item it ends the list there, as Enter on it does. The list opens again with its
         * header after it, where items follow. */
        {EJ "\\list{\\item{A}\n\\item{bcd}}\n\nef}\n", 7, false, false,
         EJ "\\list{\\item{A}}\n\nbcd\n\nef}\n", 4},
        {EJ "\\list{\\item{A}\n\\item{bcd}}\n\nef}\n", 4, true, true,
         EJ "\\list{\\item{Abcd}}\n\nef}\n", 4},
        {EJ "\\blankline()\n\n\\heading{Hello}\n\nab}\n", 0, false, false,
         EJ "\\heading{Hello}\n\nab}\n", 0},
        {EJ "\\list{\\item{Ab}\n\\item{}}\n\nef}\n", 8, false, false,
         EJ "\\list{\\item{Ab}}\n\n\\blankline\n\nef}\n", 5},
        {EJ "\\list{\\item{Ab}\n\\item{}\n\\item{Cd}}\n\nef}\n", 8, false, false,
         EJ "\\list{\\item{Ab}}\n\n\\blankline\n\n\\list{\\item{Cd}}\n\nef}\n", 5},
        {EJ "\\list{\\item{}\n\\item{Ab}}\n\nef}\n", 3, false, false,
         EJ "\\blankline\n\n\\list{\\item{Ab}}\n\nef}\n", 0},
        {EJ "\\list{\\item{}}\n\nef}\n", 3, false, false, EJ "\\blankline\n\nef}\n", 0},
        {EJ "\\list{\\item{}\n\\item{}\n\\item{Cd}}\n\nef}\n", 6, false, false,
         EJ "\\list{\\item{}}\n\n\\blankline\n\n\\list{\\item{Cd}}\n\nef}\n", 3},
        /* Backspace on that empty paragraph takes it back: the lists become one again, or the list
         * ends where it did, the caret at the end of the earlier list's last item's text. */
        {EJ "\\list{\\item{Ab}}\n\n\\blankline()\n\n\\list{\\item{Cd}}\n\nef}\n", 5, false, false,
         EJ "\\list{\\item{Ab}\n\\item{Cd}}\n\nef}\n", 5},
        {EJ "\\list{\\item{Ab}}\n\n\\blankline()\n\nef}\n", 5, false, false,
         EJ "\\list{\\item{Ab}}\n\nef}\n", 5},
        {EJ "\\list{\\item{}\n\\item{Cd}}\n\nef}\n", 6, false, false,
         EJ "\\list{\\item{}}\n\nCd\n\nef}\n", 3},
        /* Delete on an empty item takes it, the next item in its place. */
        {EJ "\\list{\\item{Ab}\n\\item{}\n\\item{Cd}}\n\nef}\n", 8, false, true,
         EJ "\\list{\\item{Ab}\n\\item{Cd}}\n\nef}\n", 8},
        /* Scopes stay; an item's marker goes with its list; a nested list's item becomes a
         * paragraph of the item that holds the list. */
        {EJ "\\list{\\item{\\emph{A}}\n\\item{\\strong{b}cd}}\n\nef}\n", 7, false, false,
         EJ "\\list{\\item{\\emph{A}}}\n\n\\strong{b}cd\n\nef}\n", 4},
        {EJ "\\list{\\item{A}\n  \\item(marker: \"-\"){bcd}}\n\nef}\n", 5, false, false,
         EJ "\\list{\\item{A}}\n\nbcd\n\nef}\n", 4},
        {EJ "\\list{\\item{A}\n\\item{\\list{\\item{x}\n\\item{y}}}}\n\nef}\n", 14, false, false,
         EJ "\\list{\\item{A}\n\\item{\\list{\\item{x}}\n\ny}}\n\nef}\n", 11},
        /* The paragraph after a list joins its last item, Backspace at its start or Delete at the
         * item's end, and a list of the same header after it joins the list, the inverse of making
         * an item a paragraph; Delete before a heading or a list takes the heading's or first
         * item's text into the paragraph. */
        {EJ "\\list{\\item{A}}\n\nbcd\n\n\\list{\\item{C}}}\n", 4, false, false,
         EJ "\\list{\\item{Abcd}\n\\item{C}}}\n", 4},
        {EJ "\\list{\\item{A}\n\\item{bcd}}\n\nef}\n", 10, true, true,
         EJ "\\list{\\item{A}\n\\item{bcdef}}}\n", 10},
        {EJ "ab\n\n\\heading{Hello}\n\nef}\n", 2, true, true, EJ "abHello\n\nef}\n", 2},
        {EJ "ab\n\n\\list{\\item{C}\n\\item{D}}\n\nef}\n", 2, true, true,
         EJ "abC\n\n\\list{\\item{D}}\n\nef}\n", 2},
        /* Text on the line before the heading: the heading still ends that paragraph. */
        {EJ "Zero.\n\\heading{Title}\n\nOne.}\n", 10, false, false,
         EJ "Zero.\n\\heading{TitleOne.}}\n", 10},
        /* A heading in a \\block, CRLF, and spans in the heading. */
        {EJ "\\block{\n  \\heading(level: 2){He}\n\n  llo\n\n  ab}}\n", 2, false, false,
         EJ "\\block{\n  \\heading(level: 2){Hello}\n\n  ab}}\n", 2},
        {EJ "\\heading{Hel}\r\n\r\nlo\r\n\r\nab}\r\n", 3, false, false,
         EJ "\\heading{Hello}\r\n\r\nab}\r\n", 3},
        {EJ "\\heading{He\\strong{l}}\n\n\\strong{lo} x\n\nab}\n", 3, true, true,
         EJ "\\heading{He\\strong{llo} x}\n\nab}\n", 3},
        /* A heading Enter split in the middle joins back, Backspace at the second's start or
         * Delete at the first's end; Delete takes in a heading of another kind too, the first's
         * options kept. */
        {EJ "\\heading{Hel}\n\n\\heading{lo}\n\nab}\n", 3, false, false,
         EJ "\\heading{Hello}\n\nab}\n", 3},
        {EJ "\\heading(level: 2){Hel}\n\n\\heading(level: 2){lo}\n\nab}\n", 3, true, true,
         EJ "\\heading(level: 2){Hello}\n\nab}\n", 3},
        {EJ "\\heading(id: h, level: 2){Hel}\n\n\\heading(level: 2){lo}\n\nab}\n", 3, false, false,
         EJ "\\heading(id: h, level: 2){Hello}\n\nab}\n", 3},
        {EJ "\\heading{Hel}\n\n\\heading(level: 3){lo}\n\nab}\n", 3, true, true,
         EJ "\\heading{Hello}\n\nab}\n", 3},
        /* Backspace at a heading's start after an ordinary paragraph joins its text to it, as
         * Word joins paragraphs, the earlier one's kind kept: the heading goes, with the line
         * endings that keep text written after it apart, one space at the seam kept; after a
         * heading of another kind the two join, the first's options kept; at the start of the
         * text nothing changes, and Delete before it does as Backspace at it. "ab" 0-1, "Hello"
         * 2-6; "Zero." 0-4, "Title" 5-9. */
        {EJ "ab\n\n\\heading{Hello}}\n", 2, false, false, EJ "abHello}\n", 2},
        {EJ "ab \n\n\\heading{Hello}\n\nef}\n", 2, false, false, EJ "ab Hello\n\nef}\n", 3},
        {EJ "ab \n\n\\heading{Hello}\n\nef}\n", 2, true, true, EJ "ab Hello\n\nef}\n", 2},
        {EJ "\\heading{Hel}\n\n\\heading(level: 3){lo}\n\nab}\n", 3, false, false,
         EJ "\\heading{Hello}\n\nab}\n", 3},
        {EJ "Zero.\n\\heading{Title}\nOne.}\n", 5, false, false, EJ "Zero.Title\n\nOne.}\n", 5},
        {EJ "\\heading(level: 2){In brief}\n\nab}\n", 0, false, false, NULL, 0},
        {EJ "\\heading(h){Hel}\n\nlo\n\nab}\n", 3, false, false, EJ "\\heading(h){Hello}\n\nab}\n",
         3},
        {EJ "\n  \\heading{Hello}\n\n  ab}\n", 0, false, false, NULL, 0},
        /* Across a \\quote's or \\block's edge, the earlier paragraph's style kept: its first
         * paragraph joins the text before (its header written again before the rest, or its
         * closing gone, a blank line keeping the text after apart), the text after joins its last.
         * "The ribbon:" 0-10, "Do not." 11-17, "Nobody." 18-24; "Prev." 0-4, "A." 5-6, "B." 7-8. */
        {EJ "The ribbon:\n\\quote{Do not.}\nNobody.}\n", 11, false, false,
         EJ "The ribbon:Do not.\n\nNobody.}\n", 11},
        {EJ "The ribbon:\n\\quote{Do not.}\nNobody.}\n", 11, true, true,
         EJ "The ribbon:Do not.\n\nNobody.}\n", 11},
        {EJ "The ribbon:\n\\quote{Do not.}\nNobody.}\n", 18, false, false,
         EJ "The ribbon:\n\\quote{Do not.Nobody.}}\n", 18},
        {EJ "The ribbon:\n\\quote{Do not.}\nNobody.}\n", 18, true, true,
         EJ "The ribbon:\n\\quote{Do not.Nobody.}}\n", 18},
        {EJ "The ribbon: \\quote{Do.\n\nNot.}\nNobody.}\n", 11, false, false,
         EJ "The ribbon: Do.\n\n\\quote{Not.}\nNobody.}\n", 12},
        {EJ "Prev.\n\n\\quote{A.\n\nB.}\n\nNext.}\n", 5, false, false,
         EJ "Prev.A.\n\n\\quote{B.}\n\nNext.}\n", 5},
        {EJ "Prev.\n\n\\quote{A.\n\nB.}\n\nNext.}\n", 9, false, false,
         EJ "Prev.\n\n\\quote{A.\n\nB.Next.}}\n", 9},
        {EJ "Prev.\n\n\\block{A.}\n\nNext.}\n", 7, true, true, EJ "Prev.\n\n\\block{A.Next.}}\n",
         7},
        /* A list after a heading: its first item's text joins the heading and the emptied list
         * goes (EDITING "The general edit"). */
        {EJ "\\heading{Hel}\n\n\\list{\\item{lo}}\n\nab}\n", 3, true, true,
         EJ "\\heading{Hello}\n\nab}\n", 3},
    };

    bool passed = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2036, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target caret;
            CHECK(stop_target(session, rows[row].at, rows[row].after, &caret));
            bool committed = false;
            CHECK(key_delete(session, caret, rows[row].forward, 1, &committed));
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            const char *want = rows[row].expected ? rows[row].expected : rows[row].source;
            if (committed != (rows[row].expected != NULL) || length != strlen(want) ||
                memcmp(bytes, want, length))
            {
                fprintf(stderr, "join after split: row %zu mode %d %s [%.*s]\n", row, mode,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
                passed = false;
                litryn_editor_session_destroy(session);
                continue;
            }
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t at = 0;
                CHECK(caret_logical(session, &at));
                if (at != rows[row].caret)
                {
                    fprintf(stderr, "join after split: row %zu caret %zu\n", row, at);
                    passed = false;
                }
                CHECK(undo_step(session, 2, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(undo_step(session, 3, true, &report) &&
                      bytes_are(session, rows[row].expected));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef EJ
    CHECK(passed);
    puts("PASS Backspace and Delete join what Enter split in a heading or an item back, and remove "
         "an empty item, equal to cold");
    return true;
}

/* Arrows across a container's boundary (EDITING "Keyboard navigation"): from the end of the
 * first text Right and Down reach the next text, and from the start of the next Left and Up reach
 * the first, across an item's marker line as across a paragraph's boundary: item to item, a
 * paragraph and a list either way, a nested list, an item's two paragraphs, a heading and a block
 * either way. Home and End stay on their line, past no marker. */
static bool arrows_cross_containers(void)
{
#define AC(body) "\\paginate(text){" body "}\n"
    static const char *sources[] = {
        AC("ab\n\ncd"),
        AC("\\list{\\item{ab}\n\\item{cd}}"),
        AC("ab\n\n\\list{\\item{cd}}"),
        AC("\\list{\\item{ab}}\n\ncd"),
        AC("\\list{\\item{ab\n\n\\list{\\item{cd}}}}"),
        AC("\\list{\\item{\\list{\\item{ab}}}\n\\item{cd}}"),
        AC("\\list{\\item{ab\n\ncd}}"),
        AC("\\heading{ab}\n\ncd"),
        AC("ab\n\n\\heading{cd}"),
        AC("\\heading{ab}\n\n\\list{\\item{cd}}"),
        AC("\\list{\\item{ab}}\n\n\\heading{cd}"),
        AC("\\block{ab}\n\ncd"),
        AC("ab\n\n\\block{cd}"),
        AC("\\block{\\list{\\item{ab}\n\\item{cd}}}"),
        /* An explicit story set in a frame (one element written on two lines). */
        ("\\page(p,width:8in,height:10in){\\frame(f,x:1in,y:1in,width:3in,height:8in)}\n"
         "\\story(s,through:[f]){\\list{\\item{ab}\n\\item{cd}}}\n"),
    };
    /* The session's own movement index: the worker builds none (the browser's inspection engine
     * does, from this code: editor_story_typing_browser). */
    {
        for (size_t row = 0; row < sizeof(sources) / sizeof(*sources); ++row)
        {
            case_line = (int)row;
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2042, &policy, sources[row],
                      strlen(sources[row]), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            /* Framed: the held lines are counted in the frames' reading order (the unframed view's
             * line order: native_navigation's oracle). */
            CHECK(geometry.framed);
            /* "ab"'s end and "cd"'s start: the first text's last stop, the last text's first. */
            litryn_native_edit_stop first = {0}, last = {0}, end = {0}, start = {0};
            bool any = false;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop s;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &s) !=
                    LITRYN_OK)
                {
                    continue;
                }
                if (!any || s.logical < first.logical)
                {
                    first = s;
                }
                if (!any || s.logical > last.logical)
                {
                    last = s;
                }
                any = true;
            }
            CHECK(any && first.target != last.target);
            bool have_end = false, have_start = false;
            for (size_t i = 0; i < geometry.count * 2; ++i)
            {
                litryn_native_edit_stop s;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &s) !=
                    LITRYN_OK)
                {
                    continue;
                }
                if (s.target == first.target && s.after && (!have_end || s.logical > end.logical))
                {
                    end = s;
                    have_end = true;
                }
                if (s.target == last.target && !s.after &&
                    (!have_start || s.logical < start.logical))
                {
                    start = s;
                    have_start = true;
                }
            }
            CHECK(have_end && have_start);

            static const struct
            {
                litryn_native_edit_direction direction;
                bool from_end;
            } moves[] = {{LITRYN_NATIVE_EDIT_RIGHT, true},
                         {LITRYN_NATIVE_EDIT_DOWN, true},
                         {LITRYN_NATIVE_EDIT_LEFT, false},
                         {LITRYN_NATIVE_EDIT_UP, false}};

            for (size_t m = 0; m < sizeof(moves) / sizeof(*moves); ++m)
            {
                const litryn_native_edit_stop *from = moves[m].from_end ? &end : &start;
                litryn_native_edit_hit hit;
                CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, from->id,
                                              moves[m].direction, from->x, &hit) == LITRYN_OK);
                const size_t want = moves[m].from_end ? last.target : first.target;
                if (hit.outcome != LITRYN_NATIVE_EDIT_CARET || hit.stop.target != want)
                {
                    fprintf(stderr, "arrows: row %zu move %zu outcome %d target %zu\n", row, m,
                            (int)hit.outcome, hit.stop.target);
                }
                CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.target == want);
                /* Right from the end and Left from the start take one step: to the next text's
                 * start or its first letter's end (a paragraph's shared boundary), and back. */
                if (moves[m].direction == LITRYN_NATIVE_EDIT_RIGHT)
                {
                    CHECK(hit.stop.logical <= start.logical + 1);
                }
                if (moves[m].direction == LITRYN_NATIVE_EDIT_LEFT)
                {
                    CHECK(hit.stop.logical + 1 >= end.logical);
                }
            }
            /* Home and End keep to their own text's line. */
            litryn_native_edit_hit edge;
            CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, start.id, true,
                                               &edge) == LITRYN_OK &&
                  edge.outcome == LITRYN_NATIVE_EDIT_CARET && edge.stop.target == last.target);
            CHECK(litryn_native_edit_line_edge(snap.interaction, geometry.identity, end.id, false,
                                               &edge) == LITRYN_OK &&
                  edge.outcome == LITRYN_NATIVE_EDIT_CARET && edge.stop.target == first.target &&
                  edge.stop.logical == first.logical);
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef AC
    puts("PASS arrows cross item, list, heading and block boundaries both ways as they cross "
         "paragraphs; Home and End keep to their line");
    return true;
}

/* Enter over a selection holding a note's whole mark, in an ordinary paragraph (EDITING
 * "Enter in a heading or a list item"): the selection goes, the mark with its note, and the
 * paragraph breaks where it stood; spaces starting the rest stay as written; at the
 * paragraph's start an empty paragraph stands before the rest. Equal to cold, the caret at the
 * rest's start, one Undo step, Undo and Redo exact; as the session's default and as the worker
 * runs it. "ab" 0-1, the mark 2, " cd" 3-5; a range from its first stop to its last. */
static bool enter_over_note_mark(void)
{
#define EN "\\paginate(text){ab\\footnote{N} cd\n\nef}\n"
#define EO(rest) "\\paginate(text){" rest "\n\nef}\n"
#define EP "\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 0.15in, height: 0.15in)}\n"
#define EG "\\group(width: 0.15in, height: 0.15in, alt: \"Dot\"){\\dot}"
#define EH(after) EO("\\heading{ab\\footnote{N} cd}" after)

    static const struct
    {
        const char *source;
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *expected; /* NULL: refused, bytes kept. */
        size_t caret;
    } rows[] = {
        {EN, 1, false, 4, true, EO("a\n\ncd"), 1},
        {EN, 1, false, 5, true, EO("a\n\nd"), 1},
        /* The space beside the mark shows at the new paragraph's start (EDITING "Enter"). */
        {EN, 2, true, 3, false, EO("ab\n\n\\space()cd"), 2},
        {EN, 0, false, 3, false, EO("\\blankline\n\n\\space()cd"), 0},
        {EN, 2, true, 6, true, EO("ab\n\n\\blankline"), 2},
        /* An inline picture, one object of its line. */
        {EP EO("ab" EG " cd"), 1, false, 6, true, EP EO("a\n\ncd"), 1}, /* Its stops 2 and 5. */
        /* CRLF, and a block's indented body: its line ending and indent. */
        {"\\paginate(text){ab\\footnote{N} cd\r\n\r\nef}\r\n", 1, false, 4, true,
         "\\paginate(text){a\r\n\r\ncd\r\n\r\nef}\r\n", 1},
        {EO("\\block{\n  ab\\footnote{N} cd}"), 1, false, 4, true, EO("\\block{\n  a\n\n  cd}"), 1},
        /* An end inside a scope's text (the rest starting at the scope): the general edit opens
         * the scope again (EDITING "The general edit"). A range's end is a text's stop, so a rest
         * cannot start at a mark; two marks selected go together. */
        {EO("ab\\footnote{N}\\strong{cd} ef"), 1, false, 3, false, EO("a\n\n\\strong{cd} ef"), 1},
        {EO("ab\\footnote{N}\\footnote{M} cd"), 1, false, 4, false, EO("a\n\n\\space()cd"), 1},
        /* Both ends in a paragraph's \strong: it closes and opens again. */
        {EO("\\strong{ab\\footnote{N} cd}"), 1, false, 4, true, EO("\\strong{a}\n\n\\strong{cd}"),
         1},
        /* A heading's text: the range goes, then the heading's rule (EDITING "Enter in a
         * heading or a list item"): the rest the next heading, an empty paragraph after the heading
         * at its end and before it at its start; all of its text, an empty heading and an empty
         * paragraph after it. */
        {EH(""), 1, false, 4, true, EO("\\heading{a}\n\n\\heading{cd}"), 1},
        {EH(""), 2, true, 3, false, EO("\\heading{ab}\n\n\\heading{\\space()cd}"), 2},
        {EH(""), 0, false, 4, true, EO("\\blankline\n\n\\heading{cd}"), 0},
        {EH(""), 2, true, 6, true, EO("\\heading{ab}\n\n\\blankline"), 2},
        {EH(""), 0, false, 6, true, EO("\\heading{}\n\n\\blankline"), 0},
        {"\\paginate(text){\\heading{ab\\footnote{N} cd}\r\n\r\nef}\r\n", 1, false, 4, true,
         "\\paginate(text){\\heading{a}\r\n\r\n\\heading{cd}\r\n\r\nef}\r\n", 1},
        /* Within one span the span closes and reopens; ends in two scopes alike. */
        {EO("\\heading{\\strong{ab\\footnote{N} cd}}"), 1, false, 4, true,
         EO("\\heading{\\strong{a}}\n\n\\heading{\\strong{cd}}"), 1},
        {EO("\\heading{ab\\footnote{N}\\strong{cd}}"), 1, false, 3, false,
         EO("\\heading{a}\n\n\\heading{\\strong{cd}}"), 1},
        /* An item's text: the rest the next item (the item's marker stands at 0 to 2). */
        {EO("\\list{\\item{ab\\footnote{N} cd}}"), 4, false, 7, true,
         EO("\\list{\\item{a}\n\\item{cd}}"), 7},
        {EO("\\list{\\item{ab\\footnote{N} cd}}"), 5, true, 9, true,
         EO("\\list{\\item{ab}\n\\item{}}"), 8},
        {EP EO("\\list{\\item{ab" EG " cd}}"), 4, false, 9, true,
         EP EO("\\list{\\item{a}\n\\item{cd}}"), 7},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            const char *source = rows[row].source;
            const char *expected = rows[row].expected;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2035,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            CHECK(range_edit(session, rows[row].from, rows[row].from_after, rows[row].to,
                             rows[row].to_after, NULL, true, 1, &committed));
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            if (committed != (expected != NULL) ||
                !bytes_are(session, expected ? expected : source))
            {
                fprintf(stderr, "enter over note mark: row %zu mode %d %s [%.*s]\n", row, mode,
                        committed ? "committed" : "refused", (int)length, (const char *)bytes);
            }
            CHECK(committed == (expected != NULL) &&
                  bytes_are(session, expected ? expected : source));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != rows[row].caret)
                {
                    fprintf(stderr, "enter over note mark: row %zu caret %zu\n", row, caret);
                }
                CHECK(caret == rows[row].caret);
                CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source));
                CHECK(undo_step(session, 3, true, &report) && bytes_are(session, expected));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef EH
#undef EG
#undef EP
#undef EO
#undef EN
    puts("PASS Enter over a selection holding a note's mark or an inline picture breaks its "
         "paragraph there, and in a heading's or an item's text applies that text's rule after "
         "deleting it, equal to cold");
    return true;
}

/* Enter in a heading's or a list item's own text (EDITING "Enter in a heading or a list
 * item"): in a heading the text after the caret becomes the next heading of its level and style,
 * its fixed scopes and spans closed and reopened, spaces it starts with kept as written; at
 * the heading's end an empty paragraph follows, at its start one precedes; in an item the text
 * after the caret becomes the next item, an empty item at its end or start; Enter in an empty item
 * ends the list there. Over a selection, the selection goes first. Each equal to cold, one Undo
 * step, Undo and Redo exact, with the caret where the next key types; as the session's default
 * and as the worker runs it. */
static bool enter_in_container(void)
{
#define EC "\\paginate(text){"

    static const struct
    {
        const char *source;
        size_t from, to; /* Logical: a caret at from's `after` side, or from's before side to to's
                          * after side. */
        bool from_after;
        const char *expected; /* NULL: refused. */
        size_t caret;
    } rows[] = {
        /* "Hello" 0-4, "ab" 5-6. */
        {EC "\\heading{Hello}\n\nab}\n", 3, 3, false, EC "\\heading{Hel}\n\n\\heading{lo}\n\nab}\n",
         3},
        {EC "\\heading{Hello}\n\nab}\n", 5, 5, true, EC "\\heading{Hello}\n\n\\blankline\n\nab}\n",
         5},
        {EC "\\heading{Hello}\n\nab}\n", 0, 0, false, EC "\\blankline\n\n\\heading{Hello}\n\nab}\n",
         0}, /* The heading's start. */
        {EC "\\heading{Hello}\n\nab cd\n\nef}\n", 1, 3, false,
         EC "\\heading{H}\n\n\\heading{lo}\n\nab cd\n\nef}\n", 1},
        {EC "\\heading{He\\strong{llo} x}\n\nab}\n", 3, 3, false,
         EC "\\heading{He\\strong{l}}\n\n\\heading{\\strong{lo} x}\n\nab}\n", 3},
        {EC "\\heading{Hel lo}\n\nab}\n", 3, 3, false,
         EC "\\heading{Hel}\n\n\\heading{ lo}\n\nab}\n", 3},
        {EC "\\block{\n  \\heading(level: 2){Hello}\n\n  ab}}\n", 2, 2, false,
         EC "\\block{\n  \\heading(level: 2){He}\n\n  \\heading(level: 2){llo}\n\n  ab}}\n", 2},
        /* A caption holds one paragraph: at its text's end an empty paragraph follows the figure
         * and takes the caret; inside it Enter ends the figure there, the caption's rest a
         * paragraph after it (the general edit). "Cap." 10-13, "ab" 14-15. */
        {EC "\\figure{\\rectangle(width: 1in, height: 1in)\n\\caption{Cap.}}\n\nab}\n", 14, 14,
         true,
         EC "\\figure{\\rectangle(width: 1in, height: "
            "1in)\n\\caption{Cap.}}\n\n\\blankline\n\nab}\n",
         14},
        {EC "\\figure{\\rectangle(width: 1in, height: 1in)\n\\caption{Cap.}}\n\nab}\n", 12, 12,
         false, EC "\\figure{\\rectangle(width: 1in, height: 1in)\n\\caption{Ca}}\n\np.\n\nab}\n",
         12},
        /* A selection from the heading's text into a span: the general edit splits the heading
         * and its span (EDITING "The general edit"). */
        {EC "\\heading{He\\strong{llo} x}\n\nab}\n", 1, 3, false,
         EC "\\heading{H}\n\n\\heading{\\strong{lo} x}\n\nab}\n", 1},
        /* The item's marker and "Abcd" 0-?, probed. */
        {EC "\\list{\\item{Abcd}}\n\nef}\n", 4, 4, false,
         EC "\\list{\\item{A}\n\\item{bcd}}\n\nef}\n", 7},
        {EC "\\list{\\item{Abcd}}\n\nef}\n", 4, 6, false,
         EC "\\list{\\item{A}\n\\item{d}}\n\nef}\n", 7},
        {EC "\\list{\\item{Abcd}}\n\nef}\n", 7, 7, true,
         EC "\\list{\\item{Abcd}\n\\item{}}\n\nef}\n", 10}, /* The new item's caret line. */
        {EC "\\list{\\item{Abcd}}\n\nef}\n", 3, 3, false,
         EC "\\list{\\item{}\n\\item{Abcd}}\n\nef}\n", 6}, /* The item's start. */
        /* Over a selection across a note's mark: enter_over_note_mark. */
        /* The rest starting at a scope: the caret goes into its text; a caret at a scope's edge
         * cuts outside it, the scope going whole to the rest (or staying, at its end). */
        {EC "\\list{\\item{One. \\strong{Two}}}\n\nef}\n", 7, 7, true,
         EC "\\list{\\item{One.}\n\\item{ \\strong{Two}}}\n\nef}\n", 10},
        {EC "\\list{\\item{One. \\strong{Two}}}\n\nef}\n", 8, 8, false,
         EC "\\list{\\item{One. }\n\\item{\\strong{Two}}}\n\nef}\n", 10},
        {EC "\\heading{He \\emph{\\strong{llo}} x}\n\nab}\n", 3, 3, false,
         EC "\\heading{He }\n\n\\heading{\\emph{\\strong{llo}} x}\n\nab}\n", 2},
        {EC "\\heading{He \\strong{llo} x}\n\nab}\n", 6, 6, true,
         EC "\\heading{He \\strong{llo}}\n\n\\heading{ x}\n\nab}\n", 6},
        /* The rest starting at a call holding no text: the general edit's, the rest the next
         * item. */
        {EC "\\list{\\item{One\\footnote{N} two}}\n\nef}\n", 6, 6, true,
         EC "\\list{\\item{One}\n\\item{\\footnote{N} two}}\n\nef}\n", 9},
        /* An item of two paragraphs splits like any: the rest, its later paragraph with it, is
         * the next item; at a paragraph's end that starts with an empty one, at its start the blank
         * line goes. */
        {EC "\\list{\\item{One.\n\n\\block{In.}}}\n\nef}\n", 7, 7, true,
         EC "\\list{\\item{One.}\n\\item{\\blankline\n\n\\block{In.}}}\n\nef}\n", 10},
        {EC "\\list{\\item{One.\n\nTwo.}}\n\nef}\n", 5, 5, false,
         EC "\\list{\\item{On}\n\\item{e.\n\nTwo.}}\n\nef}\n", 8},
        {EC "\\list{\\item{One.\n\nTwo.}}\n\nef}\n", 7, 7, false,
         EC "\\list{\\item{One.}\n\\item{Two.}}\n\nef}\n", 10},
        /* An empty item ends its list: the last, the first, the only and a middle one. */
        {EC "\\list{\\item{Ab}\n\\item{}}\n\nef}\n", 8, 8, false,
         EC "\\list{\\item{Ab}}\n\n\\blankline\n\nef}\n", 5},
        {EC "\\list{\\item{}\n\\item{Ab}}\n\nef}\n", 3, 3, false,
         EC "\\blankline\n\n\\list{\\item{Ab}}\n\nef}\n", 0},
        {EC "\\list{\\item{}}\n\nef}\n", 3, 3, false, EC "\\blankline\n\nef}\n", 0},
        {EC "\\list{\\item{Ab}\n\\item{}\n\\item{Cd}}\n\nef}\n", 8, 8, false,
         EC "\\list{\\item{Ab}}\n\n\\blankline\n\n\\list{\\item{Cd}}\n\nef}\n", 5},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2035, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            if (rows[row].from == rows[row].to)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, rows[row].from, rows[row].from_after, &at));
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = at,
                                           .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed = receipt.status == LITRYN_OK && receipt.update.committed;
            }
            else
            {
                CHECK(range_edit(session, rows[row].from, false, rows[row].to, true, NULL, true, 1,
                                 &committed));
            }
            if (committed != (rows[row].expected != NULL) ||
                !bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source))
            {
                size_t n = 0;
                const unsigned char *now = litryn_editor_session_bytes(session, &n);
                fprintf(stderr, "enter in container: row %zu %s [%.*s]\n", row,
                        committed ? "committed" : "refused", (int)n, (const char *)now);
            }
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            CHECK(committed == (rows[row].expected != NULL));
            if (committed)
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                CHECK(braces_kept(rows[row].source, strlen(rows[row].source), bytes, length));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != rows[row].caret)
                    fprintf(stderr, "enter in container: row %zu caret %zu\n", row, caret);
                CHECK(caret == rows[row].caret);
                CHECK(undo_step(session, 2, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(undo_step(session, 3, true, &report) &&
                      bytes_are(session, rows[row].expected));
                CHECK(undo_step(session, 4, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    /* An allocation failing at any point of the split leaves the bytes and the revision. */
    for (size_t fail = 1;; ++fail)
    {
        const size_t row = 4; /* The heading split inside its \\strong. */
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2036, &policy,
                                                      rows[row].source, strlen(rows[row].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target at;
        CHECK(stop_target(session, rows[row].from, rows[row].from_after, &at));
        const litryn_u64 revision = litryn_editor_session_state(session).revision;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = at,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        memory.fail_on_attempt = memory.attempts + fail;
        const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
        const bool failed =
            memory.fail_on_attempt != 0 && memory.attempts >= memory.fail_on_attempt;
        memory.fail_on_attempt = 0;
        const bool committed =
            r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed;
        CHECK(bytes_are(session, committed ? rows[row].expected : rows[row].source));
        CHECK(committed || litryn_editor_session_state(session).revision == revision);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (!failed)
        {
            CHECK(committed);
            break;
        }
    }
#undef EC
    puts("PASS Enter in a heading's or a list item's own text splits it, at its start, inside and "
         "at its end, over a selection too, and an empty item ends its list, equal to cold");
    return true;
}

/* An Enter row: the text, a stop (logical, its before side; SIZE_MAX: no exact row) and the
 * bytes Enter there writes. */
typedef struct
{
    const char *source;
    size_t at;
    const char *expected;
} enter_row;

/* Enter at every stop of each row's document commits, equal to cold, Undo restoring its exact
 * bytes, and at the row's stop writes its expected bytes; as the session's default and as the
 * worker runs it. At `refused` stops of each it is refused instead, as a caption's start is. */
static bool enter_every_stop(const enter_row *rows, size_t count, const char *name, size_t refused)
{
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < count; ++row)
        {
            case_line = (int)row;
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2037, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            const size_t stops = geometry.count * 2;
            size_t sequence = 1;
            size_t entered = 0, exact = 0, captions = 0;
            for (size_t i = 0; i < stops; ++i)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                litryn_native_edit_stop stop;
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK)
                {
                    continue;
                }
                litryn_live_edit_target at;
                CHECK(stop_target(session, stop.logical, stop.after, &at));
                if (at.anchor != i)
                {
                    continue; /* Another stop at that place and side: entered there. */
                }
                litryn_editor_command c = {.sequence = sequence++,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = at,
                                           .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                if (receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_CAPTION && captions < refused)
                {
                    CHECK(!receipt.update.committed && bytes_are(session, rows[row].source));
                    ++captions;
                    continue;
                }
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                {
                    fprintf(stderr, "%s: row %zu stop %zu refused\n", name, row, i);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                if (!stop.after && stop.logical == rows[row].at)
                {
                    if (!bytes_are(session, rows[row].expected))
                    {
                        size_t length = 0;
                        const char *bytes =
                            (const char *)litryn_editor_session_bytes(session, &length);
                        fprintf(stderr, "%s: row %zu wrote %.*s\n", name, row, (int)length, bytes);
                        CHECK(false);
                    }
                    ++exact;
                }
                if (litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
                    report.phase != LITRYN_LIVE_READY || !equals_cold(session, &report))
                {
                    size_t length = 0;
                    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                    fprintf(stderr,
                            "%s: row %zu stop %zu (logical %zu%s, phase %d status %d) differs "
                            "from cold: %.*s\n",
                            name, row, i, stop.logical, stop.after ? " after" : "",
                            (int)report.phase, (int)report.status, (int)length, bytes);
                    CHECK(false);
                }
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, rows[row].source));
                ++entered;
            }
            if (!entered || exact != (rows[row].expected != NULL) || captions != refused)
            {
                fprintf(stderr, "%s: row %zu entered %zu, refused %zu, its stop %zu %s\n", name,
                        row, entered, captions, rows[row].at, exact ? "reached" : "not reached");
                CHECK(false);
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    return true;
}

/* A heading ends the paragraph before it and starts the one after it wherever it is written
 * (LANGUAGE "Blocks inside a paragraph"), so text on the line after a heading, or before one, with
 * no blank line between, is a paragraph of its own. Enter at every stop of such a document
 * commits, at every heading level, the heading first or last in its text: in the heading's text
 * the rest becomes a heading of its own, its closing where it was; at the text's edge beside the
 * heading an empty paragraph goes between. Each equal to cold, Undo restoring the exact bytes. */
static bool enter_beside_heading_lines(void)
{
#define EH "\\paginate(text){"

    static const enter_row rows[] = {
        /* "Title" 0-4, "One two." 5-12. */
        {EH "\\heading{Title}\nOne two.\n}\n", 2,
         EH "\\heading{Ti}\n\n\\heading{tle}\nOne two.\n}\n"},
        {EH "\\heading{Title}\nOne two.\n}\n", 5,
         EH "\\heading{Title}\n\\blankline\n\nOne two.\n}\n"},
        {EH "\\heading{Title}\nOne two.\n}\n", 0,
         EH "\\blankline\n\n\\heading{Title}\nOne two.\n}\n"},
        /* "One two." 0-7, "Title" 8-12. */
        {EH "One two.\n\\heading{Title}\n}\n", 10,
         EH "One two.\n\\heading{Ti}\n\n\\heading{tle}\n}\n"},
        {EH "One two.\n\\heading{Title}\n}\n", 8,
         EH "One two.\n\n\\blankline\n\n\\heading{Title}\n}\n"},
        /* The heading on the same line as the text after it. */
        {EH "\\heading{Title} One two.\n}\n", 2,
         EH "\\heading{Ti}\n\n\\heading{tle} One two.\n}\n"},
        /* Text on the lines both sides. "Zero." 0-4, "Title" 5-9, "One." 10-13. */
        {EH "Zero.\n\\heading{Title}\nOne.\n}\n", 7,
         EH "Zero.\n\\heading{Ti}\n\n\\heading{tle}\nOne.\n}\n"},
        {EH "Zero.\n\\heading{Title}\nOne.\n}\n", 5,
         EH "Zero.\n\n\\blankline\n\n\\heading{Title}\nOne.\n}\n"},
        {EH "Zero.\n\\heading{Title}\nOne.\n}\n", 10,
         EH "Zero.\n\\heading{Title}\n\\blankline\n\nOne.\n}\n"},
        {EH "\\heading(level: 2){Head}\nText here.\n\n\\heading(level: 3){Next}\nMore.\n}\n",
         SIZE_MAX, NULL},
        {EH "\\heading(level: 4){Head}\nText.\n\\heading(level: 5){Next}\nMore.\n"
            "\\heading(level: 6){Last}\n}\n",
         SIZE_MAX, NULL},
        {EH "\\heading(level: 1){Head}\n  Indented text.\n  \\heading(level: 2){Next}\n}\n",
         SIZE_MAX, NULL},
    };

    CHECK(enter_every_stop(rows, sizeof(rows) / sizeof(*rows), "enter beside heading lines", 0));
#undef EH
    puts("PASS Enter at every stop beside a heading written with text on its next or previous "
         "line, at every level and first or last in its text, equal to cold, Undo exact");
    return true;
}

/* Enter at every stop of every block kind whose text starts or ends with whitespace or an atom:
 * a heading, a list's item, a quote, a table's cell, a figure's caption and a note. A heading's
 * visible edge is its edge (EDITING "Enter in a heading or a list item"): before only whitespace
 * Enter adds a paragraph after it, as at its end, and the heading keeps that whitespace; after only
 * whitespace, one before it.
 */
static bool enter_in_block_kinds_beside_atoms(void)
{
#define EP "\\paginate(text){"
#define FIG "\\figure{\\group(width: 1in, height: 0.5in){}"

    static const enter_row rows[] = {
        /* "Title" 0-4, the space 5. */
        {EP "\\heading{Title\\space}\nOne.\n}\n", 5,
         EP "\\heading{Title\\space}\n\n\\blankline\n\nOne.\n}\n"},
        {EP "\\heading{Title\\space}\n}\n", 5, EP "\\heading{Title\\space}\n\n\\blankline\n}\n"},
        /* The space 0, "Title" 1-5. */
        {EP "Zero.\n\\heading{\\space()Title}\nOne.\n}\n", 6,
         EP "Zero.\n\n\\blankline\n\n\\heading{\\space()Title}\nOne.\n}\n"},
        {EP "\\heading{Title }\nOne.\n}\n", SIZE_MAX, NULL},
        {EP "\\heading{ Title\\space()\\space}\nOne.\n}\n", SIZE_MAX, NULL},
        {EP "\\heading{\\tab()Title\\newline}\nOne.\n}\n", SIZE_MAX, NULL},
        {EP "\\heading(level: 2){\\space()Ti tle\\space}\n}\n", SIZE_MAX, NULL},
        {EP "\\list{\\item{\\space()One\\space}\n\\item{Two }}\n\nAfter.\n}\n", SIZE_MAX, NULL},
        {EP "\\list{\\item{ One}\n\\item{\\tab()Two\\nobreak{}}}\n\nAfter.\n}\n", SIZE_MAX, NULL},
        {EP "Before.\n\\quote{\\space()Do it.\\space}\nAfter.\n}\n", SIZE_MAX, NULL},
        {EP "Before.\n\\quote{ Do it. }\nAfter.\n}\n", SIZE_MAX, NULL},
        {EP "\\table{\\row{\\cell{\\space()a\\space}\\cell{ b }}}\nAfter.\n}\n", SIZE_MAX, NULL},
        {EP "Text\\footnote{\\space()A note.\\space} more.\n}\n", SIZE_MAX, NULL},
        {EP "Text\\footnote{ A note. } more.\n}\n", SIZE_MAX, NULL},
    };

    static const enter_row captions[] = {
        {EP FIG "\\caption{\\space()Depths\\space}}\nAfter.\n}\n", SIZE_MAX, NULL},
        {EP FIG "\\caption{ Depths }}\nAfter.\n}\n", SIZE_MAX, NULL},
    };

    CHECK(enter_every_stop(rows, sizeof(rows) / sizeof(*rows), "enter in block kinds", 0));
    CHECK(enter_every_stop(captions, sizeof(captions) / sizeof(*captions), "enter in captions", 1));
#undef FIG
#undef EP
    puts("PASS Enter at every stop of a heading, an item, a quote, a cell, a caption and a note "
         "whose text starts or ends with whitespace or an atom splits it or adds a paragraph "
         "beside it, equal to cold, Undo exact");
    return true;
}

/* Enter beside and between text atoms (LANGUAGE "\\space, \\newline, \\tab, \\nobreak, \\blankline,
 * \\break") splits the paragraph there as beside any character, at a paragraph's start and end and
 * inside formatting scopes: the atoms after the caret start the new paragraph, written as they
 * were. */
static bool enter_beside_atoms(void)
{
#define EA "\\paginate(text){"

    static const enter_row rows[] = {
        /* "test" 0-3, the space 4. */
        {EA "test\\space}\n", 4, EA "test\n\n\\space}\n"},
        {EA "test\\space}", 4, EA "test\n\n\\space}"},
        {EA "a\\tab()b\\nobreak{}c}\n", SIZE_MAX, NULL},
        {EA "a\\space\\space()b}\n", SIZE_MAX, NULL},
        {EA "a\\newline()b\\newline}\n", SIZE_MAX, NULL},
        {EA "\\space()ab}\n", SIZE_MAX, NULL},
        {EA "ab \\page-number of \\page-count}\n", SIZE_MAX, NULL},
        {EA "\\strong{a\\space()b}\\emph{\\tab}c}\n", SIZE_MAX, NULL},
        {EA "One.\n\nTwo\\space\n\nThree.}\n", SIZE_MAX, NULL},
        {EA "a\\space b\\tab c}\n", SIZE_MAX, NULL},
    };
    CHECK(enter_every_stop(rows, sizeof(rows) / sizeof(*rows), "enter beside atoms", 0));
#undef EA
    puts("PASS Enter at every stop beside and between text atoms, at a paragraph's edges and in "
         "scopes, splits the paragraph, equal to cold, Undo exact");
    return true;
}

/* Whether the session's bytes are `expected`, reporting nothing. */
static bool holds_bytes(litryn_editor_session *session, const char *expected)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    return length == strlen(expected) && !memcmp(bytes, expected, length);
}

/* A key at the caret the last edit left (its relocation), Backspace and Delete with the range to
 * the adjacent stop as the editor sends them; whether it committed. */
static bool key_at_caret(litryn_editor_session *session, litryn_u64 *sequence,
                         litryn_live_edit_action action, bool *committed)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target caret;
    if (!relocated_caret(session, &caret))
    {
        size_t n = 0;
        const unsigned char *now = litryn_editor_session_bytes(session, &n);
        fprintf(stderr, "no relocated caret: [%.*s]\n", (int)n, (const char *)now);
        return false;
    }
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    if (action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
        litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor,
                                    action == LITRYN_LIVE_EDIT_DELETE_FORWARD, &hit) == LITRYN_OK &&
        hit.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        caret.focus = hit.stop.id;
    }
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = action};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    return true;
}

/* Enter in a block's text, as Word does (EDITING "Enter"): at every stop of a paragraph in a named
 * or unnamed \block, a \quote and a list item, Enter splits it within its block, which keeps its
 * style; a second Enter at the caret the first left adds an empty paragraph there, never at the
 * block's start; Backspace after one Enter, and twice after two, gives back the exact bytes, and so
 * does Undo of each; between paragraphs too, a line ending written for a space or past the blank
 * line kept, and the spaces at a seam beside a script or a scope. As the session's default and as
 * the worker runs it. */
static bool enter_in_blocks_at_every_stop(void)
{
    static const char *const sources[] = {
        ("\\style(opening, first-indent: 0pt)\n\\paginate(text){\\block(opening){At nine, in the\n"
         "corner. Yet the papers.}\n\nNext.}\n"),
        "\\paginate(text){\\block{One two. Three four.}}\n",
        "\\paginate(text){The ribbon:\n\\quote{Do not throw. They prove.}\nNobody.}\n",
        "\\paginate(text){\\list{\\item{One two.}\n\\item{Three.}}\n\nAfter.}\n",
        /* The list's closing on a line of its own, which its last item's text takes back. */
        "\\paginate(text){\\list{\\item{One two.}\n\\item{Three.}\n}\n\nAfter.}\n",
        /* A space written as a line ending, and two blank lines between paragraphs. */
        "\\paginate(text){ab for\neach day.\n\n\nNext.}\n",
        /* A seam beside a script and a scope, whose spaces stay where Enter leaves them. */
        "\\paginate(text){\\block{Rate m^{3} of water, m\\strong{3} and more.}}\n",
    };
    size_t checked = 0;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t k = 0; k < sizeof(sources) / sizeof(*sources); ++k)
        {
            case_line = (int)k;
            litryn_live_native_policy worker = worker_policy(false);
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            const size_t length = strlen(sources[k]);
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2102, &policy,
                                                          sources[k], length, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
            const size_t stops = geometry.count * 2;
            litryn_u64 sequence = 1;
            for (size_t i = 0; i < stops; ++i)
            {
                for (int presses = 1; presses <= 2; ++presses)
                {
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY);
                    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                    litryn_native_edit_stop stop;
                    if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i,
                                                    &stop) != LITRYN_OK)
                    {
                        continue;
                    }
                    litryn_live_edit_target at;
                    CHECK(stop_target(session, stop.logical, stop.after, &at));
                    if (at.anchor != i)
                    {
                        continue;
                    }
                    litryn_editor_command c = {.sequence = sequence++,
                                               .revision =
                                                   litryn_editor_session_state(session).revision,
                                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                               .target = at,
                                               .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
                    litryn_editor_receipt receipt;
                    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                    if (receipt.status != LITRYN_OK || !receipt.update.committed)
                    {
                        if (!receipt.edit_refusal || !holds_bytes(session, sources[k]))
                        {
                            fprintf(stderr,
                                    "enter refused: source %zu stop %zu presses %d status %d "
                                    "committed %d refusal %u\n",
                                    k, i, presses, (int)receipt.status,
                                    (int)receipt.update.committed, receipt.edit_refusal);
                        }
                        CHECK(receipt.edit_refusal && bytes_are(session, sources[k]));
                        continue;
                    }
                    size_t first_length = 0;
                    const unsigned char *first =
                        litryn_editor_session_bytes(session, &first_length);
                    size_t p1 = 0;
                    while (p1 < length && p1 < first_length && first[p1] == sources[k][p1])
                    {
                        ++p1;
                    }
                    char *copy = malloc(first_length + 1);
                    CHECK(copy);
                    memcpy(copy, first, first_length);
                    bool committed = false;
                    if (presses == 2)
                    {
                        CHECK(key_at_caret(session, &sequence, LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                           &committed));
                        size_t second_length = 0;
                        const unsigned char *second =
                            litryn_editor_session_bytes(session, &second_length);
                        size_t p2 = 0;
                        while (p2 < first_length && p2 < second_length && second[p2] == copy[p2])
                        {
                            ++p2;
                        }
                        if (!committed || p2 + 16 < p1)
                        {
                            fprintf(stderr, "enter twice: source %zu stop %zu %s (%zu, %zu)\n", k,
                                    i, committed ? "moved" : "refused", p1, p2);
                        }
                        CHECK(committed && p2 + 16 >= p1);
                    }
                    free(copy);
                    /* In a list, Backspace at an item's start first makes it a paragraph, as
                     * Word takes its bullet away, and the next joins it to the item before; a
                     * second Enter on the empty item left the list, which one Backspace takes
                     * back. */
                    const bool listed = k == 3 || k == 4;
                    int backs = 0;
                    for (int back = 0; back < (listed ? 2 * presses : presses); ++back)
                    {
                        if ((listed ? back >= 1 : back >= presses) &&
                            holds_bytes(session, sources[k]))
                        {
                            break;
                        }
                        ++backs;
                        CHECK(key_at_caret(session, &sequence, LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                           &committed));
                        if (!committed)
                        {
                            size_t n = 0;
                            const unsigned char *now = litryn_editor_session_bytes(session, &n);
                            fprintf(stderr,
                                    "backspace refused: source %zu stop %zu press %d [%.*s]\n", k,
                                    i, back, (int)n, (const char *)now);
                        }
                        CHECK(committed);
                    }
                    if (!holds_bytes(session, sources[k]))
                    {
                        fprintf(stderr, "enter then backspace: source %zu stop %zu presses %d\n", k,
                                i, presses);
                    }
                    CHECK(bytes_are(session, sources[k]));
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                    for (int undo = 0; undo < presses + backs; ++undo)
                    {
                        CHECK(undo_step(session, (size_t)sequence++, false, &report));
                    }
                    if (!holds_bytes(session, sources[k]))
                    {
                        fprintf(stderr, "undo inexact: source %zu stop %zu presses %d\n", k, i,
                                presses);
                    }
                    CHECK(bytes_are(session, sources[k]));
                    ++checked;
                }
            }
            litryn_editor_session_destroy(session);
        }
    }
    printf("PASS Enter, Enter twice, Backspace after each and Undo at %zu stops of a named and an "
           "unnamed \\block, a \\quote, a list item, paragraphs parted by line endings and a "
           "script's and a scope's seams: the split "
           "stays in its block, the second Enter at the caret, the bytes given back exactly\n",
           checked);
    return true;
}

/* Every refusal of Enter, Backspace or Delete at a stop of the current publication reaches the
 * receipt named, with the source bytes it would have changed (EDITING "Planners and admission"):
 * none is the bare "cannot be made here". Enter at the start of a caption after its
 * picture is `caption`; Enter where the rest would start at a note's mark is the general edit's and
 * commits (EDITING "The general edit"). The bytes stay. */
static bool refusals_named(void)
{
    static const char *const sources[] = {
        ("\\paginate(text){\\figure{\\rectangle(width: 1in, height: 1in)\n"
         "\\caption{A small caption.}}\n\nAfter.}\n"),
        "\\paginate(text){\\list{\\item{One\\footnote{N} two}}\n\nef}\n",
        "\\paginate(text){Lead \\color(red){red} text.\n-- a comment\nMore \\nobreak{ } here.}\n",
    };
    static const litryn_live_edit_action actions[] = {LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                                      LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                                      LITRYN_LIVE_EDIT_DELETE_FORWARD};
    size_t refused = 0, captions = 0, generally = 0;
    for (size_t k = 0; k < sizeof(sources) / sizeof(*sources); ++k)
    {
        case_line = (int)k;
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2101, &policy,
                                                      sources[k], strlen(sources[k]), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        const size_t stops = geometry.count * 2;
        litryn_u64 sequence = 1;
        for (size_t i = 0; i < stops; ++i)
        {
            for (size_t a = 0; a < sizeof(actions) / sizeof(*actions); ++a)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                      litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
                litryn_native_edit_stop stop;
                if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) !=
                    LITRYN_OK)
                {
                    continue;
                }
                litryn_live_edit_target at;
                CHECK(stop_target(session, stop.logical, stop.after, &at));
                if (at.anchor != i)
                {
                    continue;
                }
                litryn_editor_command c = {.sequence = sequence++,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = at,
                                           .action = actions[a]};
                litryn_native_edit_hit hit;
                if (actions[a] != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
                    litryn_native_edit_adjacent(snap.interaction, geometry.identity, i,
                                                actions[a] == LITRYN_LIVE_EDIT_DELETE_FORWARD,
                                                &hit) == LITRYN_OK &&
                    hit.outcome == LITRYN_NATIVE_EDIT_CARET)
                {
                    c.target.focus = hit.stop.id;
                }
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                if (receipt.status == LITRYN_OK)
                {
                    if (receipt.update.committed)
                    {
                        generally += k == 1 && a == 0;
                        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                              report.phase == LITRYN_LIVE_READY);
                        CHECK(undo_step(session, (size_t)sequence++, false, &report) &&
                              bytes_are(session, sources[k]));
                    }
                    continue;
                }
                if (!receipt.edit_refusal || !receipt.has_selection)
                {
                    fprintf(stderr, "refusals named: source %zu stop %zu action %zu unnamed\n", k,
                            i, a);
                }
                CHECK(receipt.edit_refusal && receipt.has_selection &&
                      receipt.selection_from <= receipt.selection_to &&
                      bytes_are(session, sources[k]));
                ++refused;
                captions +=
                    k == 0 && a == 0 && receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_CAPTION;
            }
        }
        litryn_editor_session_destroy(session);
    }
    CHECK(refused && captions && generally);
    printf(
        "PASS each of %zu refusals of Enter, Backspace and Delete at every stop beside a caption, "
        "a note's mark, a colour scope, a comment line and a non-breaking space is named and "
        "located, the bytes kept\n",
        refused);
    return true;
}

static litryn_u64 long_word_digest(const void *data, size_t length)
{
    const unsigned char *p = data;
    litryn_u64 h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; ++i)
        h = (h ^ p[i]) * UINT64_C(1099511628211);
    return h;
}

/* The first caret stop at logical `at` in the session's one paragraph, either side. */
static bool word_stop(litryn_editor_session *session, size_t at, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == at)
        {
            *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                             .generation = snap.generation,
                                             .revision = snap.revision,
                                             .attempt = snap.attempt,
                                             .publication = snap.publication,
                                             .evaluation = geometry.identity.evaluation,
                                             .resources = geometry.identity.resources,
                                             .target = stop.target,
                                             .anchor = i,
                                             .focus = i};
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* A word over a million bytes edits as a short one (DEVELOPMENT "No artificial limits").
 * Typing at its middle, Backspace and Delete at its start, middle and end, erasing a
 * selected letter and Enter at its middle each commit the bytes a byte model gives, and the last
 * state equals a cold session's facts. Release only: each composition of the word takes seconds,
 * the session about 3 GB. */
static bool long_word_editing(void)
{
    enum
    {
        WORD = 1000001
    };

    static const char prefix[] = "\\paginate(s){", suffix[] = "}\n";
    const size_t p = sizeof(prefix) - 1;
    size_t length = p + WORD + sizeof(suffix) - 1;
    char *model = malloc(length + 4);
    CHECK(model != NULL);
    memcpy(model, prefix, p);
    memset(model + p, 'a', WORD);
    memcpy(model + p + WORD, suffix, sizeof(suffix) - 1);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1990, &policy, model,
                                                  length, NULL, 0, NULL, &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    /* Typed at the middle: X before letter WORD / 2. */
    CHECK(type_at(session, WORD / 2, 0, "X", 1));
    memmove(model + p + WORD / 2 + 1, model + p + WORD / 2, length - p - WORD / 2);
    model[p + WORD / 2] = 'X';
    ++length;
    size_t now = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &now);
    CHECK(now == length && !memcmp(bytes, model, length));

    /* Backspace and Delete of the first, a middle and the last letter, then a middle letter
     * erased as a selection of it. */
    static const struct
    {
        int place; /* 0 start, 1 middle, 2 end */
        litryn_live_edit_action action;
    } edits[] = {{0, LITRYN_LIVE_EDIT_DELETE_BACKWARD}, {1, LITRYN_LIVE_EDIT_DELETE_FORWARD},
                 {2, LITRYN_LIVE_EDIT_DELETE_BACKWARD}, {2, LITRYN_LIVE_EDIT_DELETE_FORWARD},
                 {0, LITRYN_LIVE_EDIT_DELETE_FORWARD},  {1, LITRYN_LIVE_EDIT_DELETE_BACKWARD},
                 {1, LITRYN_LIVE_EDIT_REPLACE_RANGE}};

    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
    {
        const size_t letters = length - p - (sizeof(suffix) - 1);
        /* The letter erased, and the caret beside it. */
        const size_t gone = edits[i].place == 0   ? 0
                            : edits[i].place == 1 ? letters / 2
                                                  : letters - 1;
        const bool forward = edits[i].action == LITRYN_LIVE_EDIT_DELETE_FORWARD;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* As the hosts send them: Backspace and Delete erase the range from the caret to the
         * stop past the cluster beside it. */
        litryn_live_edit_target target, other;
        CHECK(word_stop(session, forward ? gone : gone + 1, &target));
        if (edits[i].action == LITRYN_LIVE_EDIT_REPLACE_RANGE)
        {
            CHECK(word_stop(session, gone, &other));
            target.anchor = other.anchor;
        }
        else
        {
            litryn_live_snapshot snap;
            litryn_native_edit_view geometry;
            litryn_native_edit_hit hit;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_adjacent(snap.interaction, geometry.identity, target.anchor,
                                              forward, &hit) == LITRYN_OK);
            CHECK(hit.outcome == LITRYN_NATIVE_EDIT_CARET &&
                  hit.stop.logical == (forward ? gone + 1 : gone));
            target.focus = hit.stop.id;
        }
        litryn_editor_command c = {.sequence = 2 + i,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = target,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        memmove(model + p + gone, model + p + gone + 1, length - p - gone - 1);
        --length;
        bytes = litryn_editor_session_bytes(session, &now);
        CHECK(now == length && !memcmp(bytes, model, length));
    }
    /* The facts equal a cold session's; one session at a time keeps the peak at one's. */
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    /* Enter at the middle: a blank line between the halves. */
    {
        const size_t letters = length - p - (sizeof(suffix) - 1), at = letters / 2;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        CHECK(word_stop(session, at, &caret));
        litryn_editor_command c = {.sequence = 100,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        memmove(model + p + at + 2, model + p + at, length - p - at);
        memcpy(model + p + at, "\n\n", 2);
        length += 2;
        bytes = litryn_editor_session_bytes(session, &now);
        CHECK(now == length && !memcmp(bytes, model, length));
    }
    /* The facts equal a cold session's, by length and 64-bit FNV-1a digest: one session and one
     * facts vector at a time keep the peak at one session's. */
    litryn_vector facts = {0};
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                      512 * 1024 * 1024, &facts) == LITRYN_OK);
    const size_t warm_length = facts.length;
    const litryn_u64 warm = long_word_digest(facts.data, facts.length);
    litryn_vector_destroy(&facts);
    litryn_editor_session_destroy(session);
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 1991, &policy, model,
                                                  length, NULL, 0, NULL, &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_facts(session, report.revision, report.publication,
                                      512 * 1024 * 1024, &facts) == LITRYN_OK);
    CHECK(facts.length == warm_length && long_word_digest(facts.data, facts.length) == warm);
    printf("long word: facts %zu bytes\n", warm_length);
    litryn_vector_destroy(&facts);
    litryn_editor_session_destroy(session);
    free(model);
    puts("PASS a word past the planners' fixed byte allowance edits as a short one");
    return true;
}

/* A stop's place: its page, line and box. */
static bool stop_place(litryn_editor_session *session, const litryn_live_edit_target *caret,
                       litryn_native_edit_stop *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    return litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret->focus, out) ==
           LITRYN_OK;
}

/* Where a stop's caret stands on the page, and that a click there takes it. */
static bool stop_ends(litryn_editor_session *session, const litryn_native_edit_stop *stop,
                      litryn_i64 out[4])
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    return litryn_native_edit_stop_ends(snap.interaction, geometry.identity, stop->id, out) ==
               LITRYN_OK &&
           litryn_native_edit_frame_point(snap.interaction, geometry.identity, stop->target,
                                          SIZE_MAX, stop->page, out[0] + (out[2] - out[0]) / 2,
                                          out[1] + (out[3] - out[1]) / 2, &hit) == LITRYN_OK &&
           hit.outcome == LITRYN_NATIVE_EDIT_CARET && hit.stop.logical == stop->logical;
}

/* Two carets' ends equal but for what a turn's products round. */
static bool ends_near(const litryn_i64 a[4], const litryn_i64 b[4])
{
    for (int i = 0; i < 4; ++i)
    {
        if (a[i] - b[i] > 4 || b[i] - a[i] > 4)
        {
            return false;
        }
    }
    return true;
}

/* Enter, Backspace and Delete at a caret in an empty block (EDITING "Empty paragraphs and blocks"),
 * and Backspace taking a block's last text or before its first: each result's bytes, its caret
 * placed and its cold build equal. */
static bool empty_block_keys(void)
{
    static const char head[] = "\\paginate(t, width: 4in, height: 6in, margin: 0.5in){\n";

    static const struct
    {
        /* The caret's byte marked `[`; after each key, NULL for no change, "" for not tried. */
        const char *source, *keys[3];
    } rows[] = {
        {"One.\n\n\\heading{[}\n\nTwo.",
         {"One.\n\n\\heading{}\n\n\\blankline\n\nTwo.", "One.\n\nTwo.", "One.\n\nTwo."}},
        {"\\heading{[}\n\nTwo.", {"\\heading{}\n\n\\blankline\n\nTwo.", "Two.", "Two."}},
        {"One.\n\\heading{[}\nTwo.",
         {"One.\n\\heading{}\n\n\\blankline\n\nTwo.", "One.\n\nTwo.", "One.\n\nTwo."}},
        {"One.\n\n\\heading{[ }", {"One.\n\n\\heading{ }\n\n\\blankline", "One.", "One."}},
        {"\\blankline\n\n\\heading{[}\n\n\\heading{B}",
         {"\\blankline\n\n\\heading{}\n\n\\blankline\n\n\\heading{B}",
          "\\blankline\n\n\\heading{B}", "\\blankline\n\n\\heading{B}"}},
        {"\\list{\\item{A}}\n\n\\heading{[}\n\nTwo.",
         {"\\list{\\item{A}}\n\n\\heading{}\n\n\\blankline\n\nTwo.", "\\list{\\item{A}}\n\nTwo.",
          "\\list{\\item{A}}\n\nTwo."}},
        /* An item that holds comments alone: its line, and its place out of the list, is below
         * them. */
        {"\\list{\n  \\item{\n    -- a\n[  }\n  \\item{B}\n}",
         {"-- a\n\\blankline\n\n\\list{\n  \\item{B}\n}",
          "-- a\n\\blankline\n\n\\list{\n  \\item{B}\n}", "\\list{\n  -- a\n  \\item{B}\n}"}},
        {"\\list{\n  \\item{A}\n  \\item{\n    -- a\n[  }\n}\n\nTwo.",
         {"\\list{\n  \\item{A}\n}\n\n-- a\n\\blankline\n\nTwo.",
          "\\list{\n  \\item{A}\n}\n\n-- a\n\\blankline\n\nTwo.",
          "\\list{\n  \\item{A}\n  -- a\n}\n\nTwo."}},
        {"\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)\n\\caption{[}}\n\nTwo.",
         {"\\figure{\\rectangle(width: 1in, height: 0.5in, fill: "
          "red)\n\\caption{}}\n\n\\blankline\n\nTwo.",
          NULL, NULL}},
        {"\\table{\\caption{[}\\row{A|B}}\n\nTwo.", {NULL, NULL, NULL}},
        {"\\table{\\row{A|B}\\caption{[}}\n\nTwo.",
         {"\\table{\\row{A|B}\\caption{}}\n\n\\blankline\n\nTwo.", NULL, NULL}},
        /* The empty paragraph Enter wrote after text at its body's end. */
        {"\\block{One.\n\n[\\blankline}\n\nTwo.",
         {"", "\\block{One.}\n\nTwo.", "\\block{One.}\n\nTwo."}},
        {"\\block{One.\n\n[\\blankline\n}\n\nTwo.",
         {"", "\\block{One.\n}\n\nTwo.", "\\block{One.\n}\n\nTwo."}},
        {"One.\n\n[\\blankline", {"", "One.", "One."}},
        {"\\block{\\strong{One.}\n\n[\\blankline}\n\nTwo.",
         {"", "\\block{\\strong{One.}}\n\nTwo.", "\\block{\\strong{One.}}\n\nTwo."}},
        {"\\list{\\item{A}\n\\item{[}\n\\item{B}}",
         {"\\list{\\item{A}}\n\n\\blankline\n\n\\list{\\item{B}}",
          "\\list{\\item{A}}\n\n\\blankline\n\n\\list{\\item{B}}", "\\list{\\item{A}\n\\item{B}}"}},
        {"One.\n\n\\quote{[}\n\nTwo.",
         {"One.\n\n\\quote{\\blankline\n\n\\blankline}\n\nTwo.", "One.\n\nTwo.", "One.\n\nTwo."}},
        {"One.\n\n\\quote{\\heading{[}}\n\nTwo.",
         {"One.\n\n\\quote{\\heading{}\n\n\\blankline}\n\nTwo.", "One.\n\nTwo.", "One.\n\nTwo."}},
        {"Text\\footnote{[}.\n\nTwo.",
         {"Text\\footnote{\\blankline\n\n\\blankline}.\n\nTwo.", NULL, NULL}},
        {"\\table{\\row{\\cell{[}|B}}", {"\\table{\\row{\\cell{\\newline}|B}}", NULL, NULL}},
        /* A cell's and a caption's first word has nothing before it, however the cell before ends.
         */
        {"\\table{\\row{A\\newline{}|[B}}", {"", NULL, ""}},
        {"\\table{\\row{A|\\cell{B\\newline{}}}\n  \\caption{[C}}", {"", NULL, ""}},
        /* The words of a link whose address is a problem are not on the page: no key beside it
         * takes them. */
        {"One\\link(\"a\"){two three}[ four.", {"", NULL, ""}},
        {"One[\\link(\"a\"){two three} four.", {"", "", NULL}},
        {"One.\n\n\\heading{A[}\n\nTwo.", {"", "One.\n\n\\heading{}\n\nTwo.", ""}},
        {"One.\n\n\\heading{\\emph{A[}}\n\nTwo.", {"", "One.\n\n\\heading{}\n\nTwo.", ""}},
        {"One.\n\n\\heading{A[\\space}\n\nTwo.", {"", "One.\n\n\\heading{\\space}\n\nTwo.", ""}},
        {"\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)\n\\caption{A[}}\n\nTwo.",
         {"", "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)\n\\caption{}}\n\nTwo.",
          ""}},
        {"\\figure{\\rectangle(width: 1in, height: 0.5in, fill: "
         "red)\n\\caption{\\strong{A[}}}\n\nTwo.",
         {"", "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)\n\\caption{}}\n\nTwo.",
          ""}},
        {"One.\n\n\\quote{\nA[\n}\n\nTwo.", {"", "One.\n\n\\quote{}\n\nTwo.", ""}},
        {"One.\n\n\\block(space-before: 6pt){A[}\n\nTwo.",
         {"", "One.\n\n\\block(space-before: 6pt){}\n\nTwo.", ""}},
        {"Text\\footnote{\\emph{A[}}.\n\nTwo.", {"", "Text\\footnote{}.\n\nTwo.", ""}},
        {"\\list{\\item{\\emph{A[}}}", {"", "\\list{\\item{}}", ""}},
        {"\\table{\\row{\\cell{\\emph{A[}}|B}}", {"", "\\table{\\row{\\cell{}|B}}", ""}},
        {"One.\n\n\\emph{A[}\n\nTwo.", {"", "One.\n\n\\blankline\n\nTwo.", ""}},
        {"One.\n\nA[\n\nB \\emph{C.\n\nTwo.",
         {"", "One.\n\n\\blankline\n\nB \\emph{C.\n\nTwo.", ""}},
        {"One.\n\n\\format(font-size: 10pt)[[A[]]\n\nTwo.",
         {"", "One.\n\n\\blankline\n\nTwo.", ""}},
        {"One.\n\n\\verbatim{A[}\n\nTwo.", {"", "One.\n\n\\blankline\n\nTwo.", ""}},
        {"One.\n\n\\verbatim[=[\nA[\n]=]\n\nTwo.", {"", "One.\n\n\\blankline\n\nTwo.", ""}},
        {"\\heading{A}\nB[\n\n\\heading{C}", {"", "\\heading{A}\n\\blankline\n\n\\heading{C}", ""}},
        {"\\heading{A}\n\\strong{B[}", {"", "\\heading{A}\n\\blankline", ""}},
        {"One.\n\n\\ellipse(anchor: free, width: 9mm, height: 6mm)B[\n\nTwo.",
         {"", "One.\n\n\\ellipse(anchor: free, width: 9mm, height: 6mm)\\blankline\n\nTwo.", ""}},
        {"\\list{\\item{\\ellipse(anchor: free, width: 9mm, height: 6mm)\n\nB[}}",
         {"", "\\list{\\item{\\ellipse(anchor: free, width: 9mm, height: 6mm)\n\n\\blankline}}",
          ""}},
        {"\\list{\\item{One.\n\nB[\n\nTwo.}}",
         {"", "\\list{\\item{One.\n\n\\blankline\n\nTwo.}}", ""}},
        /* The empty paragraph Enter wrote after a heading, a quote or a figure, at the body's end
         * and before text: exactly its bytes go. */
        {"\\block{One.\n\n\\heading{A}\n\n[\\blankline}\n\nTwo.",
         {"", "\\block{One.\n\n\\heading{A}}\n\nTwo.", "\\block{One.\n\n\\heading{A}}\n\nTwo."}},
        {"\\block{One.\n\n\\heading{}\n\n[\\blankline}\n\nTwo.",
         {"", "\\block{One.\n\n\\heading{}}\n\nTwo.", "\\block{One.\n\n\\heading{}}\n\nTwo."}},
        {"\\block{\\quote{A}\n\n[\\blankline}\n\nTwo.",
         {"", "\\block{\\quote{A}}\n\nTwo.", "\\block{\\quote{A}}\n\nTwo."}},
        {"\\block{\\heading{A}\n\n-- c\n[\\blankline}\n\nTwo.",
         {"", "\\block{\\heading{A}\n\n-- c\n}\n\nTwo.",
          "\\block{\\heading{A}\n\n-- c\n}\n\nTwo."}},
        {"One.\n\n\\heading{A}\n\n[\\blankline\n\nTwo.",
         {"", "One.\n\n\\heading{A}\n\nTwo.", "One.\n\n\\heading{A}\n\nTwo."}},
        {"\\block{One.\n\n\\heading{[}}\n\nTwo.",
         {"\\block{One.\n\n\\heading{}\n\n\\blankline}\n\nTwo.", "\\block{One.}\n\nTwo.", ""}},
        {"One.\n\n\\break(column)\n\n[\\blankline\n\n\\break(column)\n\nTwo.",
         {"", "One.\n\n\\break(column)\n\n\\break(column)\n\nTwo.",
          "One.\n\n\\break(column)\n\n\\break(column)\n\nTwo."}},
        {"[\\blankline\n\n\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)}\n\nTwo.",
         {"", "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)}\n\nTwo.",
          "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)}\n\nTwo."}},
        /* An object in its line has a place for the caret beside it. */
        {"[\\blankline\n\n\\rectangle(width: 1in, height: 0.5in, fill: red)",
         {"", "\\rectangle(width: 1in, height: 0.5in, fill: red)",
          "\\rectangle(width: 1in, height: 0.5in, fill: red)"}},
        {"\\ellipse(width: 1in, height: 0.5in)\n\n[\\blankline\n\n\\ellipse(width: 1in, height: "
         "0.5in)",
         {"", "\\ellipse(width: 1in, height: 0.5in)\n\n\\ellipse(width: 1in, height: 0.5in)",
          "\\ellipse(width: 1in, height: 0.5in)\n\n\\ellipse(width: 1in, height: 0.5in)"}},
        /* The one line left to type beside one that stands apart stays. */
        {"[\\blankline\n\n\\rectangle(anchor: above, width: 1in, height: 0.5in)", {"", NULL, NULL}},
        /* And beside a \\break, which takes no caret either. */
        {"[\\blankline\n\n\\break(column)", {"", NULL, NULL}},
        {"\\break(column)\n\n[\\blankline", {"", NULL, NULL}},
        {"\\block{[\\blankline\n\n\\break(column)}", {"", NULL, NULL}},
        /* Displayed maths' line takes one: the empty paragraph beside it goes, as beside a
         * heading, and Enter before it writes an empty paragraph's marker. */
        {"\\equation(e){x}\n\n[\\blankline", {"", "\\equation(e){x}", "\\equation(e){x}"}},
        {"\\block{One.\n\n\\equation(e){x}\n\n[\\blankline}",
         {"", "\\block{One.\n\n\\equation(e){x}}", "\\block{One.\n\n\\equation(e){x}}"}},
        {"\\block{[\\blankline\n\n\\equation(e){x}}",
         {"", "\\block{\\equation(e){x}}", "\\block{\\equation(e){x}}"}},
        {"[\\equation(e){x}", {"\\blankline\n\n\\equation(e){x}", "", ""}},
        /* Likewise before an object standing apart, and the marker after one beside text goes. */
        {"[\\rectangle(width: 1in, height: 0.5in, fill: red)",
         {"\\blankline\n\n\\rectangle(width: 1in, height: 0.5in, fill: red)", "", ""}},
        {"One.\n\n[\\equation(e){x}", {"One.\n\n\\blankline\n\n\\equation(e){x}", "", ""}},
        {"One.\n\n\\rectangle(width: 1in, height: 0.5in, fill: red)\n\n[\\blankline",
         {"", "One.\n\n\\rectangle(width: 1in, height: 0.5in, fill: red)",
          "One.\n\n\\rectangle(width: 1in, height: 0.5in, fill: red)"}},
        /* Nothing is before the first word of a cell or of the text, and nothing behind its last,
         * though an object standing free is. */
        {"\\table{\\row{a | \\ellipse(anchor: free, width: 9mm, height: 6mm)[two}}",
         {"", NULL, ""}},
        {"\\ellipse(anchor: free, width: 9mm, height: 6mm)\n\\heading{[two}", {"", NULL, ""}},
        {"\\ellipse(anchor: free, width: 9mm, height: 6mm)\n[two", {"", NULL, ""}},
        {"One[\\ellipse(anchor: free, width: 9mm, height: 6mm)", {"", "", NULL}},
    };

    static const litryn_live_edit_action actions[] = {LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                                      LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                                      LITRYN_LIVE_EDIT_DELETE_FORWARD};
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    bool passed = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (size_t k = 0; k < 3; ++k)
        {
            const char *mark = strrchr(rows[row].source, '['), *expected = rows[row].keys[k];
            if (expected && !*expected)
            {
                continue;
            }
            const size_t at = (size_t)(mark - rows[row].source);
            char source[512], after[512];
            snprintf(source, sizeof(source), "%s%.*s%s\n}\n", head, (int)at, rows[row].source,
                     mark + 1);
            snprintf(after, sizeof(after), "%s%s\n}\n", head, expected ? expected : "");
            const char *wanted = expected ? after : source;
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2420, &policy,
                                                          source, strlen(source), NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            litryn_live_edit_target caret, settled;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY &&
                  byte_stop(session, sizeof(head) - 1 + at, &caret));
            const litryn_editor_command c = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = caret,
                                             .action = actions[k]};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            size_t length;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            bool ok = length == strlen(wanted) && !memcmp(bytes, wanted, length) &&
                      receipt.update.committed == (expected != NULL);
            if (ok && expected)
            {
                ok = litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                     report.phase == LITRYN_LIVE_READY && relocated_caret(session, &settled) &&
                     equals_cold(session, &report);
            }
            if (!ok)
            {
                fprintf(stderr, "empty block keys: row %zu key %zu: %.*s\n", row, k, (int)length,
                        bytes);
                passed = false;
            }
            litryn_editor_session_destroy(session);
        }
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    CHECK(passed);
    puts("PASS Enter, Backspace and Delete in an empty heading, caption, item, quote, note and "
         "cell, Backspace taking a block's last text, each keeping a caret, the empty paragraph "
         "beside displayed maths going as beside a heading, and the one line left beside objects "
         "or a break staying");
    return true;
}

/* Enter over selected text: the text goes, then Enter does what it does there without a selection
 * (EDITING "Enter in a heading or a list item"); refused, it says why and the bytes stay. */
static bool enter_over_text(void)
{
    static const char head[] = "\\paginate(t, width: 4in, height: 6in, margin: 0.5in){\n";
#define EF_FIG "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)\n"

    static const struct
    {
        /* The selection between `<` and `>`, or the caret at `<`; NULL after for a refusal. */
        const char *source, *after;
        litryn_live_edit_refusal refusal;
    } rows[] = {
        /* Beside a paragraph holding a problem (an `\\emph` left open, which takes the
         * story's closing brace). */
        {"A.\n\n<\\blankline\n\nBy \\emph{in.\n\nAfter.",
         "A.\n\n\\blankline\n\n\\blankline\n\nBy \\emph{in.\n\nAfter.", 0},
        /* Beside one whose open `(` would take it, a letter typed. */
        {"A \\strong(\n\n<\\blankline\n\nAfter.", NULL, LITRYN_LIVE_EDIT_REFUSAL_PROBLEM},
        /* An empty paragraph beside any complete call: its neighbour stays whole. */
        {"A.\n\n<\\blankline\n\nTwo \\verb{x}.",
         "A.\n\n\\blankline\n\n\\blankline\n\nTwo \\verb{x}.", 0},
        {"A \\verb{x}.\n\n<\\blankline\n\nTwo.",
         "A \\verb{x}.\n\n\\blankline\n\n\\blankline\n\nTwo.", 0},
        {"A.\n\n<\\blankline\n\n\\rectangle(width: 10mm, height: 5mm)\n\nTwo.",
         "A.\n\n\\blankline\n\n\\blankline\n\n\\rectangle(width: 10mm, height: 5mm)\n\nTwo.", 0},
        {"A.\n\n<\\blankline\n\n\\group(width: 10mm, height: 5mm){\\rectangle(width: 10mm, height: "
         "5mm)}\n\nTwo.",
         "A.\n\n\\blankline\n\n\\blankline\n\n\\group(width: 10mm, height: 5mm){\\rectangle(width: "
         "10mm, height: 5mm)}\n\nTwo.",
         0},
        {"One.\n\n\\heading{<Title>}\n\nTwo.", "One.\n\n\\heading{}\n\n\\blankline\n\nTwo.", 0},
        {"One.\n\n\\heading(intro, level: 2){<Title>}\n\nTwo.",
         "One.\n\n\\heading(intro, level: 2){}\n\n\\blankline\n\nTwo.", 0},
        {"One.\n\n\\heading{<Ti\\footnote{N}tle>}\n\nTwo.",
         "One.\n\n\\heading{}\n\n\\blankline\n\nTwo.", 0},
        {"One.\n\n\\heading{\\strong{<Title>}}\n\nTwo.",
         "One.\n\n\\heading{}\n\n\\blankline\n\nTwo.", 0},
        {"One.\n\n\\heading{<Title>}", "One.\n\n\\heading{}\n\n\\blankline", 0},
        {"One.\n\\heading{<Title>}\nTwo.", "One.\n\\heading{}\n\n\\blankline\n\nTwo.", 0},
        {"\\list{\\item{A}\n\\item{<B>}\n\\item{C}}\n\nTwo.",
         "\\list{\\item{A}\n\\item{}\n\\item{}\n\\item{C}}\n\nTwo.", 0},
        {"\\list{\\item{<A>}}\n\nTwo.", "\\list{\\item{}\n\\item{}}\n\nTwo.", 0},
        {"\\list{\\item{\\emph{<A>}}}\n\nTwo.", "\\list{\\item{}\n\\item{}}\n\nTwo.", 0},
        {"\\list{\\item{<A>\n\\list{\\item{B}}}}\n\nTwo.",
         "\\list{\\item{}\n\\item{\\blankline\n\\list{\\item{B}}}}\n\nTwo.", 0},
        {"\\quote{<A>}\n\nTwo.", "\\quote{\\blankline\n\n\\blankline}\n\nTwo.", 0},
        {"\\block{<A>}\n\nTwo.", "\\block{\\blankline\n\n\\blankline}\n\nTwo.", 0},
        {"One.\\footnote{<N>}\n\nTwo.", "One.\\footnote{\\blankline\n\n\\blankline}\n\nTwo.", 0},
        {"<One.>\n\nTwo.", "\\blankline\n\n\\blankline\n\nTwo.", 0},
        {EF_FIG "\\caption{<Cap>}}\n\nTwo.", EF_FIG "\\caption{}}\n\n\\blankline\n\nTwo.", 0},
        {EF_FIG "\\caption{<C>ap}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {EF_FIG "\\caption{C<a>p}}\n\nTwo.", EF_FIG "\\caption{C}}\n\np\n\nTwo.", 0},
        {EF_FIG "\\caption{Ca<p>}}\n\nTwo.", EF_FIG "\\caption{Ca}}\n\n\\blankline\n\nTwo.", 0},
        {EF_FIG "\\caption{<Cap}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\figure{\\caption{<Cap>}\n\\rectangle(width: 1in, height: 0.5in)}\n\nTwo.", NULL,
         LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\figure{\\caption{<}\n\\rectangle(width: 1in, height: 0.5in)}\n\nTwo.", NULL,
         LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\figure{\\caption{Cap<}\n\\rectangle(width: 1in, height: 0.5in)}\n\nTwo.", NULL,
         LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\table{\\row{A|B}\n\\caption{<Cap>}}\n\nTwo.",
         "\\table{\\row{A|B}\n\\caption{}}\n\n\\blankline\n\nTwo.", 0},
        {"\\table{\\row{A|B}\n\\caption{C<a>p}}\n\nTwo.",
         "\\table{\\row{A|B}\n\\caption{C}}\n\np\n\nTwo.", 0},
        {"\\table{\\row{A|B}\n\\caption{Ca<p>}}\n\nTwo.",
         "\\table{\\row{A|B}\n\\caption{Ca}}\n\n\\blankline\n\nTwo.", 0},
        {"\\table{\\row{A|B}\n\\caption{Cap<}}\n\nTwo.",
         "\\table{\\row{A|B}\n\\caption{Cap}}\n\n\\blankline\n\nTwo.", 0},
        {"\\table{\\row{A|B}\n\\caption{C<ap}}\n\nTwo.",
         "\\table{\\row{A|B}\n\\caption{C}}\n\nap\n\nTwo.", 0},
        {"\\table{\\row{A|B}\n\\caption{<Cap}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\table{\\row{A|B}\n\\caption{<}}\n\nTwo.",
         "\\table{\\row{A|B}\n\\caption{}}\n\n\\blankline\n\nTwo.", 0},
        {"\\table{\\caption{<Cap>}\n\\row{A|B}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\table{\\caption{C<a>p}\n\\row{A|B}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\table{\\caption{Cap<}\n\\row{A|B}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\table{\\caption{<}\n\\row{A|B}}\n\nTwo.", NULL, LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
        {"\\table{\\row{<A>|B}}\n\nTwo.", "\\table{\\row{\\newline|B}}\n\nTwo.", 0},
    };

    bool passed = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        const char *given = rows[row].source, *expected = rows[row].after;
        const size_t from = strcspn(given, "<"), to = strcspn(given, ">");
        const size_t rest = given[to] ? to + 1 : from + 1;
        char source[512], after[512];
        snprintf(source, sizeof(source), "%s%.*s%.*s%s\n}\n", head, (int)from, given,
                 given[to] ? (int)(to - from - 1) : 0, given + from + 1, given + rest);
        snprintf(after, sizeof(after), "%s%s\n}\n", head, expected ? expected : "");
        const char *wanted = expected ? after : source;
        const bool typed = rows[row].refusal == LITRYN_LIVE_EDIT_REFUSAL_PROBLEM;
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2421, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        litryn_live_edit_target target, last, settled;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY &&
              byte_stop(session, sizeof(head) - 1 + from, &target) &&
              byte_stop(session, sizeof(head) - 1 + (given[to] ? to - 1 : from), &last));
        target.focus = last.anchor;
        const litryn_editor_command c = {.sequence = 1,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = target,
                                         .action = typed ? LITRYN_LIVE_EDIT_REPLACE_RANGE
                                                         : LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                         .text = typed ? "x" : NULL,
                                         .length = typed};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        size_t length;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        bool ok = length == strlen(wanted) && !memcmp(bytes, wanted, length) &&
                  receipt.update.committed == (expected != NULL) &&
                  receipt.edit_refusal == rows[row].refusal;
        if (ok && expected)
        {
            ok = litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                 report.phase == LITRYN_LIVE_READY && relocated_caret(session, &settled) &&
                 equals_cold(session, &report) && undo_step(session, 2, false, &report) &&
                 bytes_are(session, source);
        }
        if (!ok)
        {
            fprintf(stderr, "enter over text: row %zu %s: status %d refusal %d: %.*s\n", row, given,
                    (int)receipt.status, (int)receipt.edit_refusal,
                    (int)(length - sizeof(head) - 2), bytes + sizeof(head) - 1);
            passed = false;
        }
        litryn_editor_session_destroy(session);
    }
#undef EF_FIG
    CHECK(passed);
    puts("PASS Enter over all the text of a heading, an item, a caption, a quote, a block or a "
         "note, and on an empty paragraph beside any call: as at its end, each refusal with its "
         "reason");
    return true;
}

/* What stands beside a selection stays when it is deleted, typed over or split by Enter, with the
 * caret at it: a field, code, a note's mark, an object in its line and one standing free, where the
 * selection holds a paragraph's break, and where its words are all its line or its format has. */
static bool selection_beside_atoms(void)
{
    static const char head[] = "\\paginate(t, width: 4in, height: 6in, margin: 0.5in){\n";
#define FREE "\\ellipse(anchor: free, width: 9mm, height: 6mm)"
#define BOX "\\rectangle(width: 3mm, height: 2mm)"

    static const struct
    {
        /* The selection between `<` and `>`; its words deleted, an `x` typed over them and Enter
         * over them, `|` where the letter typed next goes. */
        const char *source, *after[3];
    } rows[] = {
        {"One \\page-number()<two\n\nthree>",
         {"One \\page-number()|", "One \\page-number()x|", "One \\page-number()\n\n|\\blankline"}},
        {"<two\n\nthree>\\page-number() four",
         {"|\\page-number() four", "x|\\page-number() four",
          "\\blankline\n\n|\\page-number() four"}},
        {"\\page-number()<two\n\nthree>\\page-count()",
         {"\\page-number()|\\page-count()", "\\page-number()x|\\page-count()",
          "\\page-number()\n\n|\\page-count()"}},
        {"One \\verb{k}<two\n\nthree>, four",
         {"One \\verb{k}|, four", "One \\verb{k}x|, four", "One \\verb{k}\n\n|, four"}},
        {"One<two\n\nthree>\\footnote{n}, four",
         {"One|\\footnote{n}, four", "Onex|\\footnote{n}, four", "One\n\n|\\footnote{n}, four"}},
        {"One " BOX "<two\n\nthree>, four",
         {"One " BOX "|, four", "One " BOX "x|, four", "One " BOX "\n\n|, four"}},
        {"One" FREE "<two\n\nthree>",
         {"One" FREE "|", "One" FREE "x|", "One" FREE "\n\n|\\blankline"}},
        {"<two\n\nthree>" FREE "four", {FREE "|four", "x|" FREE "four", NULL}},
        {"One\n\n\\page-number()<two>\n\nthree",
         {"One\n\n\\page-number()|\n\nthree", "One\n\n\\page-number()x|\n\nthree", NULL}},
        {"One\n\n\\strong{<two>\\page-number()}\n\nthree",
         {"One\n\n\\strong{|\\page-number()}\n\nthree",
          "One\n\n\\strong{x|\\page-number()}\n\nthree", NULL}},
        {"One\n\n\\strong{\\page-number()<two>}\n\nthree",
         {"One\n\n\\strong{\\page-number()|}\n\nthree",
          "One\n\n\\strong{\\page-number()x|}\n\nthree", NULL}},
    };

    bool passed = true;
    for (size_t k = 0; k < 3 * (sizeof(rows) / sizeof(*rows)); ++k)
    {
        const char *const given = rows[k / 3].source;
        const char *const expected = rows[k / 3].after[k % 3];
        if (!expected)
        {
            continue;
        }
        const size_t from = strcspn(given, "<");
        const size_t to = strcspn(given, ">");
        const size_t caret = strcspn(expected, "|");
        const char *const rest = expected + caret + 1;
        const size_t line = strncmp(rest, "\\blankline", 10) ? 0 : 10; /* Typed text's place. */
        char source[512], after[2][512];
        snprintf(source, sizeof(source), "%s%.*s%.*s%s\n}\n", head, (int)from, given,
                 (int)(to - from - 1), given + from + 1, given + to + 1);
        snprintf(after[0], sizeof(after[0]), "%s%.*s%s\n}\n", head, (int)caret, expected, rest);
        snprintf(after[1], sizeof(after[1]), "%s%.*sz%s\n}\n", head, (int)caret, expected,
                 rest + line);
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2422, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_edit_target target, last;
        CHECK(ready(session) && byte_stop(session, sizeof(head) - 1 + from, &target) &&
              byte_stop(session, sizeof(head) - 1 + to - 1, &last));
        target.focus = last.anchor;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = target,
                                   .action = k % 3 < 2 ? LITRYN_LIVE_EDIT_REPLACE_RANGE
                                                       : LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                   .text = "x",
                                   .length = k % 3 == 1};
        bool ok = true;
        for (size_t step = 0; ok && step < 2; ++step)
        {
            litryn_editor_receipt receipt;
            litryn_live_report report;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            ok = receipt.status == LITRYN_OK && receipt.update.committed &&
                 bytes_are(session, after[step]) &&
                 litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                 equals_cold(session, &report) && settled_selection(session, &c.target);
            c.sequence = 2;
            c.revision = litryn_editor_session_state(session).revision;
            c.action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
            c.text = "z";
            c.length = 1;
        }
        litryn_live_report report;
        ok = ok && undo_step(session, 3, false, &report) && undo_step(session, 4, false, &report) &&
             bytes_are(session, source);
        if (!ok)
        {
            size_t length;
            const char *const bytes = (const char *)litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "beside atoms: %s, edit %zu: %.*s\n", given, k % 3,
                    (int)(length - sizeof(head) - 2), bytes + sizeof(head) - 1);
            passed = false;
        }
        litryn_editor_session_destroy(session);
    }
#undef FREE
#undef BOX
    CHECK(passed);
    puts("PASS what stands beside a selection stays where it is deleted, typed over or split by "
         "Enter, a paragraph's break within it or its words all its line has, the caret at it");
    return true;
}

/* A figure without text stops or a generated list is chosen by its authored span. Only a second key
 * on that same publication can also remove the gap between it and the original caret. */
static bool choose_object_first(void)
{
    static const char *const calls[] = {
        "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)}", "\\contents(depth: 1)",
        "\\endnotes"};
    static const char *const first[] = {"One.", "\\heading(level: 1){Title}\n\nOne.",
                                        "One.\\endnote{Keep this note.}"};
    for (size_t kind = 0; kind < sizeof(calls) / sizeof(*calls); ++kind)
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            const char *call = calls[kind];
            const char *tail = kind == 2 ? "\n\n\\endnotes" : "";
            const char *head = "\\paginate(text,width:5in,height:4in,margin:1in){";
            char source[512], expected[512];
            snprintf(source, sizeof(source), "%s%s\n\n%s\n\nTwo.%s}\n", head, first[kind], call,
                     tail);
            snprintf(expected, sizeof(expected), "%s%s\n\n%sTwo.%s}\n", head, first[kind],
                     mode ? "" : "\\blankline\n\n", tail);
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 91, &policy,
                                                          source, strlen(source), NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            litryn_live_report report;
            litryn_live_edit_target caret;
            const size_t at = (size_t)(strstr(source, "Two.") - source);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && byte_stop(session, at, &caret));
            litryn_vector json = {0};
            CHECK(litryn_editor_session_text_objects(session, caret.revision, 1u << 20, &json) ==
                  LITRYN_OK);
            char reading[2048] = {0};
            CHECK(json.length < sizeof(reading));
            memcpy(reading, json.data, json.length);
            litryn_vector_destroy(&json);
            const char *id = strstr(reading, "\"figure\":");
            size_t index = 0;
            CHECK(id && sscanf(id, "\"figure\":%zu", &index) == 1 &&
                  strstr(reading, "\"page\":0,"));
            litryn_editor_command c = {.sequence = 1,
                                       .revision = caret.revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
            litryn_editor_receipt receipt = {0};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && !receipt.update.committed &&
                  receipt.has_selection && !receipt.reveal.epoch &&
                  receipt.selection_from == (size_t)(strstr(source, call) - source) &&
                  receipt.selection_to == (size_t)(strstr(source, call) - source) + strlen(call));
            c = (litryn_editor_command){.sequence = 2,
                                        .revision = caret.revision,
                                        .kind = LITRYN_EDITOR_TEXT_OBJECT_DELETE,
                                        .from = index,
                                        .text = (const unsigned char *)"text",
                                        .length = 4,
                                        .taking = mode != 0,
                                        .target = {.publication = caret.publication + 1}};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
            c.target.publication = caret.publication;
            c.sequence++;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            size_t length;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            CHECK(length == strlen(expected) && !memcmp(bytes, expected, length) &&
                  litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            litryn_editor_session_destroy(session);
        }
    return true;
}

/* Backspace after displayed maths or an object standing apart on lines of its own, and Delete
 * before one, select it first, changing nothing; the next key takes it with the blank line beside
 * it, the text moving to its place (EDITING "The general edit"). */
static bool keys_select_apart_first(void)
{
    static const char head[] = "\\paginate(t, width: 4in, height: 6in, margin: 0.5in){\n";

    static const struct
    {
        /* The caret's byte marked `[`; the bytes after the second key. */
        const char *source;
        bool backward;
        const char *taken;
    } rows[] = {
        {"Two.[\n\n\\equation(e){x}", false, "Two."},
        {"\\equation(e){x}\n\n[Two.", true, "Two."},
        {"Two.[\n\n\\rectangle(width: 1in, height: 0.5in, fill: red)", false, "Two."},
        {"\\rectangle(width: 1in, height: 0.5in, fill: red)\n\n[Two.", true, "Two."},
        {"One.\n\n\\equation(e){x}\n\n[Two.", true, "One.\n\nTwo."},
        {"One.\n\\equation(e){x}\n[Two.", true, "One.\nTwo."},
        {"One.[\n\n\\equation(e){x}\n\nTwo.", false, "One.\n\nTwo."},
    };

    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    bool passed = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows) + 2; ++row)
    {
        /* Then the maths selected by the first key and deleted by a key that is not the next
         * (`taking` false: the client saw a press or another key between), and selected as a
         * drag selects it, its line's ending too, and deleted: each the selection's own
         * deletion, its paragraph left empty as deleting all of a paragraph's text leaves it (it
         * read `\\blankline()Two.`, the marker joined to the text after it). */
        const bool later = row == sizeof(rows) / sizeof(*rows);
        const bool dragged = row == sizeof(rows) / sizeof(*rows) + 1;
        const char *given = later || dragged ? "\\equation(e){x}\n\n[Two." : rows[row].source;
        const char *mark = strrchr(given, '[');
        const size_t at = (size_t)(mark - given);
        char source[512], after[512];
        snprintf(source, sizeof(source), "%s%.*s%s\n}\n", head, (int)at, given, mark + 1);
        snprintf(after, sizeof(after), "%s%s\n}\n", head,
                 later || dragged ? "\\blankline\n\nTwo." : rows[row].taken);
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2420, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        litryn_live_edit_target caret;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY &&
              byte_stop(session, sizeof(head) - 1 + at, &caret));
        const litryn_live_edit_action key = later || dragged || rows[row].backward
                                                ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                : LITRYN_LIVE_EDIT_DELETE_FORWARD;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = litryn_editor_session_state(session).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = key};
        litryn_editor_receipt first = {0}, second = {0};
        size_t length;
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        bool ok = true;
        if (dragged)
        {
            litryn_editor_receipt shown;
            const litryn_editor_command q = {
                .revision = c.revision, .from = sizeof(head) - 1, .to = sizeof(head) - 1 + at - 1};
            ok = litryn_editor_session_reveal(session, &q, &shown) == LITRYN_OK &&
                 shown.status == LITRYN_OK;
            first.reveal = shown.reveal;
        }
        else
        {
            CHECK(litryn_editor_session_execute(session, &c, &first) == LITRYN_OK);
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            ok = first.status == LITRYN_OK && !first.update.committed && first.has_selection &&
                 first.reveal.anchor != first.reveal.focus && length == strlen(source) &&
                 !memcmp(bytes, source, length);
        }
        if (ok)
        {
            c.sequence = 2;
            c.target = first.reveal;
            c.taking = !later && !dragged;
            if (c.taking)
            {
                /* A reversed range covers the same bytes. Only the exact selection the key
                 * returned in this publication may also take its surrounding space. */
                for (unsigned wrong = 0; wrong < 2; ++wrong)
                {
                    litryn_editor_command stale = c;
                    if (wrong)
                    {
                        ++stale.target.publication;
                    }
                    else
                    {
                        stale.target.anchor = c.target.focus;
                        stale.target.focus = c.target.anchor;
                    }
                    litryn_editor_receipt refused = {0};
                    CHECK(litryn_editor_session_execute(session, &stale, &refused) == LITRYN_OK &&
                          refused.status == LITRYN_ERROR_REVISION_MISMATCH &&
                          !refused.update.committed);
                    bytes = (const char *)litryn_editor_session_bytes(session, &length);
                    CHECK(length == strlen(source) && !memcmp(bytes, source, length));
                    ++c.sequence;
                }
            }
            CHECK(litryn_editor_session_execute(session, &c, &second) == LITRYN_OK);
            /* A lost response replays exactly. A new interpretation of the same key does not. */
            litryn_editor_receipt replay = {0};
            CHECK(litryn_editor_session_execute(session, &c, &replay) == LITRYN_OK &&
                  replay.replayed && replay.status == second.status &&
                  replay.update.revision == second.update.revision);
            c.taking = !c.taking;
            CHECK(litryn_editor_session_execute(session, &c, &replay) ==
                  LITRYN_ERROR_REVISION_MISMATCH);

            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            ok = second.status == LITRYN_OK && second.update.committed && length == strlen(after) &&
                 !memcmp(bytes, after, length) &&
                 litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                 report.phase == LITRYN_LIVE_READY && equals_cold(session, &report);
        }
        if (!ok)
        {
            fprintf(stderr,
                    "select apart: row %zu: first %d committed %d selection %d, second %d: %.*s\n",
                    row, (int)first.status, (int)first.update.committed, (int)first.has_selection,
                    (int)second.status, (int)length, bytes);
            passed = false;
        }
        litryn_editor_session_destroy(session);
    }
    session_native = saved;
    litryn_vector_destroy(&stix);
    CHECK(passed);
    puts("PASS Backspace after displayed maths or an object standing apart, and Delete before one, "
         "select it, changing nothing, and the next key takes it with its blank line; deleted "
         "later or after a drag over it, it leaves its paragraph empty");
    return true;
}

/* An empty block takes the caret where its first letter appears (EDITING "Empty paragraphs and
 * blocks"): after its number, label or marker, on that line, and the letter moves nothing. */
static bool empty_block_carets(void)
{
#define EB "\\paginate(t, width: 4in, height: 6in, margin: 0.5in){\nOne.\n\n"
#define EN "\\style(for: \\heading(level: 1), numbering: \"{n}\")\n"
#define EZ "\n\nTwo.\n}\n"
#define EC "\\style(for: \\figure, numbering: \"Figure {n}\")\n"
#define EF "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)\n"
#define EP \
    "\\let(slope: \\path{\\move(x: 0mm, y: 0mm) \\to(x: 80mm, y: 30mm)})\n" \
    "\\page(p, width: 5in, height: 5in){\n"
#define EQ "\n\\frame(b, x: 10mm, y: 80mm, width: 60mm, height: 20mm){Two.}\n}\n"

    static const struct
    {
        const char *name, *source; /* The caret's byte marked `[`. */
    } rows[] = {
        {"heading", EB "\\heading{[}" EZ},
        {"numbered heading", EN EB "\\heading{[}" EZ},
        {"heading, a space", EB "\\heading{[\\space}" EZ},
        {"numbered heading, a space", EN EB "\\heading{[\\space}" EZ},
        {"heading, a blank", EB "\\heading{[ }" EZ},
        {"caption", EB EF "\\caption{[}}" EZ},
        {"caption, a space", EB EF "\\caption{[\\space}}" EZ},
        {"heading, a comment", EB "\\heading{[--a\n}" EZ},
        {"labelled caption", EC EB EF "\\caption{[}}" EZ},
        {"labelled caption, a blank", EC EB EF "\\caption{[ }}" EZ},
        {"labelled caption, small label",
         "\\style(name: tiny, size: 6pt)\n\\style(for: \\figure, numbering: \"Figure {n}\", "
         "label-style: tiny)\n" EB EF "\\caption{[}}" EZ},
        {"item", EB "\\list{\\item{[}}" EZ},
        {"item, a space", EB "\\list{\\item{[\\space}}" EZ},
        {"item, a blank", EB "\\list{\\item{[ }}" EZ},
        {"numbered item", EB "\\list(kind: numbered){\\item{A} \\item{[}}" EZ},
        {"quote", EB "\\quote{[}" EZ},
        {"quote, a space", EB "\\quote{[\\space}" EZ},
        {"quote, a blank line", EB "\\quote{[\n\n}" EZ},
        {"quote, indented", "\\style(for: \\quote, first-indent: 12pt)\n" EB "\\quote{[}" EZ},
        {"block", EB "\\block(space-before: 6pt){[}" EZ},
        {"note", EB "Text\\footnote{[}." EZ},
        {"note, a space", EB "Text\\footnote{[\\space}." EZ},
        {"cell", EB "\\table{\\row{\\cell{[}|B}}" EZ},
        {"cell, a space", EB "\\table{\\row{\\cell{[\\space}|B}}" EZ},
        {"heading, tight leading",
         "\\style(for: \\heading(level: 1), font-size: 20pt, leading: 12pt)\n" EB
         "\\heading{[}" EZ},
        {"quote, tight leading", "\\document(font-size: 20pt, leading: 12pt)\n" EB "\\quote{[}" EZ},
        {"paragraph", EB "[\\blankline" EZ},
        {"heading, line by line",
         "\\style(for: \\heading(level: 1), font-size: 20pt, composer: line)\n" EB
         "\\heading{[}" EZ},
        {"numbered heading, line by line",
         "\\style(for: \\heading(level: 1), font-size: 20pt, composer: line, numbering: "
         "\"{n}\")\n" EB "\\heading{[}" EZ},
        {"item's empty paragraph", EB "\\list{\\item{[\\blankline}}" EZ},
        {"item's empty paragraph after an object",
         EB "\\list(kind: numbered){\\item{\\ellipse(anchor: free, width: 9mm, height: "
            "6mm)\n\n[\\blankline\n\nB}}" EZ},
        {"cell's later empty paragraph", EB "\\table{\\row{\\cell{A\n\n[\\blankline}|B}}" EZ},
        {"bare cell's empty paragraph", EB "\\table{\\row{[\\blankline|B}}" EZ},
        {"item's later empty paragraph", EB "\\list{\\item{A\n\n[\\blankline}}" EZ},
        {"paragraph, tight leading",
         "\\document(font-size: 20pt, leading: 12pt)\n" EB "[\\blankline" EZ},
        {"cell turned half", EB "\\table{\\row{\\cell(rotation: 180deg){[}|B}}" EZ},
        {"cell turned a quarter", EB "\\table{\\row{\\cell(rotation: 90deg){[}|B\\newline()C}}" EZ},
        {"cell turned three quarters",
         EB "\\table{\\row{\\cell(rotation: 270deg){[\\space}|B\\newline()C}}" EZ},
        {"turned numbered heading",
         EN EB "\\table{\\row{\\cell(rotation: "
               "270deg){\\heading{[}}|B\\newline()C\\newline()D\\newline()E}}" EZ},
        {"path", EP "\\frame(a, x: 10mm, y: 20mm, along: slope){[}" EQ},
        {"path, by its middle",
         EP "\\frame(a, x: 10mm, y: 20mm, along: slope, path-align: center){[}" EQ},
        {"path, from the ascender",
         EP "\\frame(a, x: 10mm, y: 20mm, along: slope, path-align: ascender){[}" EQ},
        {"path, numbered heading",
         EN EP "\\frame(a, x: 10mm, y: 20mm, along: slope){\\heading{[}}" EQ},
    };

#undef EB
#undef EN
#undef EZ
#undef EC
#undef EF
#undef EP
#undef EQ
    bool passed = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        char source[512];
        const char *mark = strrchr(rows[row].source, '[');
        const size_t at = (size_t)(mark - rows[row].source);
        snprintf(source, sizeof(source), "%.*s%s", (int)at, rows[row].source, mark + 1);
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2419, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        litryn_live_edit_target caret, letter, two;
        litryn_native_edit_stop before, after, below, below_after;
        litryn_i64 ends[4] = {0}, ends_after[4] = {0};
        /* A cell read upward starts as far down as its text is long. */
        const bool turns_up = strstr(source, "rotation: 90deg") != NULL;
        /* A figure's caption of one line stands in the middle: its letter spreads both ways. */
        const bool centred = strstr(source, "\\caption") != NULL;
        const char *wrong = NULL;
        if (litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
            report.phase != LITRYN_LIVE_READY)
        {
            wrong = "does not evaluate";
        }
        else if (!byte_stop(session, at, &caret) || !stop_place(session, &caret, &before) ||
                 !stop_ends(session, &before, ends) ||
                 !byte_stop(session, (size_t)(strstr(source, "Two.") - source), &two) ||
                 !stop_place(session, &two, &below))
        {
            wrong = "has no caret";
        }
        else
        {
            const litryn_editor_command c = {.sequence = 1,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = caret,
                                             .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                             .text = "H",
                                             .length = 1};
            litryn_editor_receipt receipt;
            size_t length = 0;
            /* Its place: a body written over several lines takes it on one of its own. */
            const size_t typed_at = at + (source[at] == '\n');
            if (litryn_editor_session_execute(session, &c, &receipt) != LITRYN_OK ||
                receipt.status != LITRYN_OK || !receipt.update.committed)
            {
                wrong = "refuses the letter";
            }
            else if (litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
                     report.phase != LITRYN_LIVE_READY || !equals_cold(session, &report))
            {
                wrong = "differs from cold";
            }
            else if (litryn_editor_session_bytes(session, &length)[typed_at] != 'H')
            {
                wrong = "writes the letter elsewhere";
            }
            else
            {
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                CHECK(byte_stop(session, typed_at, &letter) &&
                      stop_place(session, &letter, &after) &&
                      stop_ends(session, &after, ends_after) &&
                      byte_stop(session, (size_t)(strstr(bytes, "Two.") - bytes), &two) &&
                      stop_place(session, &two, &below_after));
                litryn_i64 place = after.x;
                if (centred)
                {
                    litryn_live_edit_target typed;
                    litryn_native_edit_stop end;
                    CHECK(byte_stop(session, typed_at + 1, &typed) &&
                          stop_place(session, &typed, &end) && end.x > after.x);
                    place += (end.x - after.x) / 2;
                }
                wrong = before.page != after.page || before.line != after.line
                            ? "stands on another line"
                        : before.x - place > centred || place - before.x > centred
                            ? "stands beside the letter's place"
                        : before.top != after.top || before.bottom != after.bottom
                            ? "has another height"
                        : !turns_up && !centred && !ends_near(ends, ends_after)
                            ? "stands turned otherwise"
                        : below.page != below_after.page || below.top != below_after.top
                            ? "moves the text below"
                            : NULL;
                if (wrong)
                {
                    fprintf(stderr,
                            "  caret line %zu x %lld [%lld, %lld], letter line %zu x %lld "
                            "[%lld, %lld], below %lld, %lld\n",
                            before.line, (long long)before.x, (long long)before.top,
                            (long long)before.bottom, after.line, (long long)after.x,
                            (long long)after.top, (long long)after.bottom, (long long)below.top,
                            (long long)below_after.top);
                }
            }
        }
        if (wrong)
        {
            fprintf(stderr, "empty block carets: %s: %s\n", rows[row].name, wrong);
            passed = false;
        }
        litryn_editor_session_destroy(session);
    }
    CHECK(passed);
    puts("PASS an empty heading, caption, item, quote, block, note and cell, and one holding only "
         "spaces, take the caret where the first letter typed appears, and the letter moves "
         "nothing");
    return true;
}

/* Planning at a small local target must still work when the syntax
 * tree has more records than an ordinary operation inspects. */
static bool edit_long_body(void)
{
    static const char head[] = "\\paginate(text){";
    static const char line[] = "\\blankline\n\n";
    static char source[sizeof(head) + 10500 * (sizeof(line) - 1)];
    size_t n = sizeof(head) - 1;
    memcpy(source, head, n);
    for (size_t i = 0; i < 10500; ++i)
    {
        memcpy(source + n, line, sizeof(line) - 1);
        n += sizeof(line) - 1;
    }
    memcpy(source + n - 2, "}\n", 3);
    test_allocator_state memory = {0};
    litryn_live_native_policy native = session_native;
    native.reuse_plans = true;
    native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    native.retention_allocator = litryn_allocator_system();
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *s;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2310, &policy,
                                                  source, n, NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    const size_t at = n - (sizeof(line) - 1);
    const litryn_editor_command q = {.revision = 1, .from = at, .to = at};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(s, &q, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    litryn_editor_command c = {.sequence = 1,
                               .revision = 1,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = receipt.reveal,
                               .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        CHECK(relocated_caret(s, &c.target));
        ++c.sequence;
        c.revision = report.revision;
        c.action = LITRYN_LIVE_EDIT_DELETE_BACKWARD;
    }
    CHECK(bytes_are(s, source));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Repeated structural keys. The batch has the bytes, cursor and Undo stops of
 * separate Enter presses, in a body whose braces stand beside its text and in one whose braces
 * stand on lines of their own. Deletion stops before the last marker, and a full
 * Backspace run undoes together. The same receipt is safe to recover exactly. */
static bool repeated_structural_keys(void)
{
    static const char *const endings[] = {"\n", "\r\n", "\r"};
    for (size_t trial = 0; trial < 8; ++trial)
    {
        const bool full = trial % 4 == 3;
        const size_t e = full ? 1 : trial % 4;
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        policy.line_ending = (litryn_authored_edit_line_ending)(LITRYN_AUTHORED_EDIT_LINE_LF + e);
        const char *ending = endings[e];
        /* Exercise both short offers and the full action byte with the longest separator. */
        const unsigned extra = full ? LITRYN_LIVE_MAX_REPEATS : 3;
        const size_t presses = extra + 1;
        char source[64 + (LITRYN_LIVE_MAX_REPEATS + 1) * (sizeof("\r\n\r\n\\blankline") - 1)];
        const char *line = trial < 4 ? "" : ending;
        char head[32], tail[8];
        const size_t at = (size_t)snprintf(head, sizeof(head), "\\paginate(text){%s", line);
        snprintf(tail, sizeof(tail), "%s}%s", line, ending);
        snprintf(source, sizeof(source), "%s\\blankline%s", head, tail);
        litryn_editor_session *s;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2114 + trial,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_receipt receipt;
        /* A line ending is one place of the projection. */
        const size_t from = trial < 4 ? at : at - strlen(line) + 1;
        const litryn_editor_command q = {.revision = 1, .from = from, .to = from};
        CHECK(litryn_editor_session_reveal(s, &q, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = receipt.reveal,
                                   .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
                                   .repeats = extra};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed && receipt.repeated == extra);
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.replayed &&
              receipt.repeated == extra);
        --c.repeats;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_editor_session_history(s).steps == presses);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && equals_cold(s, &report));
        size_t sequence = 1;
        /* Every short-run step and both sides of the last cut in the full transaction. */
        const size_t undo = full ? 1 : presses;
        for (size_t k = 0; k <= 2 * undo; ++k)
        {
            if (k)
                CHECK(undo_step(s, ++sequence, k > undo, &report));
            const size_t lines = 1 + presses - (k < undo ? k : 2 * undo - k);
            size_t end = at;
            for (size_t i = 0; i < lines; ++i)
            {
                end += (size_t)snprintf(source + end, sizeof(source) - end, "%s%s\\blankline",
                                        i ? ending : "", i ? ending : "");
            }
            snprintf(source + end, sizeof(source) - end, "%s", tail);
            CHECK(bytes_are(s, source));
            litryn_live_edit_target caret;
            CHECK(relocated_caret(s, &caret));
            /* Each line is a separate marker at logical offset zero. */
            CHECK(caret.target == lines - 1 && caret.anchor == caret.focus);
        }
        for (unsigned i = 0; i < 2; ++i)
        {
            c = (litryn_editor_command){.sequence = ++sequence,
                                        .revision = litryn_editor_session_state(s).revision,
                                        .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                        .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                        .typing = 7,
                                        .repeats = LITRYN_LIVE_MAX_REPEATS};
            CHECK(relocated_caret(s, &c.target));
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed &&
                  receipt.repeated == (i ? 0u : extra));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  equals_cold(s, &report));
            /* The last marker gone, the braces stand together. */
            char expected[64];
            if (i)
                snprintf(expected, sizeof(expected), "\\paginate(text){}%s", ending);
            else
                snprintf(expected, sizeof(expected), "%s\\blankline%s", head, tail);
            CHECK(bytes_are(s, expected));
        }
        CHECK(litryn_editor_session_history(s).steps == presses + 1);
        CHECK(undo_step(s, ++sequence, false, &report) && bytes_are(s, source));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(enter_over_selection_in_block());
    SESSION_CASE(enter_in_container());
    SESSION_CASE(enter_beside_heading_lines());
    SESSION_CASE(enter_beside_atoms());
    SESSION_CASE(enter_in_block_kinds_beside_atoms());
    SESSION_CASE(enter_over_note_mark());
    SESSION_CASE(arrows_cross_containers());
    SESSION_CASE(typing_undo_steps());
    SESSION_CASE(typed_spaces());
    SESSION_CASE(edit_long_body());
    SESSION_CASE(repeated_structural_keys());
    SESSION_CASE(empty_block_carets());
    SESSION_CASE(enter_over_text());
    SESSION_CASE(selection_beside_atoms());
    SESSION_CASE(empty_block_keys());
    SESSION_CASE(keys_select_apart_first());
    SESSION_CASE(choose_object_first());
    SESSION_CASE(join_after_split());
    SESSION_CASE(closure_without_a_graph());
    SESSION_CASE(closure_asked_once());
    SESSION_CASE(enter_beside_structure());
    SESSION_CASE(line_edges_beside_pictures());
    SESSION_CASE(typing_beside_edge_objects());
    SESSION_CASE(enter_at_paragraph_edge_caret());
    SESSION_CASE(object_edge_joins());
    SESSION_CASE(paragraph_join_in_block());
    SESSION_CASE(deletion_in_structure_text());
    SESSION_CASE(deletion_beside_structure());
    SESSION_CASE(refusals_named());
    SESSION_CASE(enter_in_blocks_at_every_stop());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--long-word"))
    {
        const bool passed = long_word_editing();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--closure"))
    {
        const bool passed = closure_asked_once();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--join"))
    {
        const bool passed = join_after_split();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--typing"))
    {
        const bool passed =
            edit_long_body() && repeated_structural_keys() && typing_undo_steps() && typed_spaces();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--empty"))
    {
        const bool passed = enter_over_text() && selection_beside_atoms() && empty_block_keys() &&
                            empty_block_carets() && keys_select_apart_first() &&
                            choose_object_first();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--arrows"))
    {
        return arrows_cross_containers() ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--enter-beside"))
    {
        const bool passed = enter_in_container() && enter_over_note_mark() &&
                            enter_beside_structure() && deletion_beside_structure() &&
                            enter_over_selection_in_block() && line_edges_beside_pictures() &&
                            typing_beside_edge_objects() && enter_at_paragraph_edge_caret() &&
                            object_edge_joins() && enter_beside_atoms() &&
                            enter_beside_heading_lines() && enter_in_block_kinds_beside_atoms();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
