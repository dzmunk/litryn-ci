/* Inline scopes under typing and deletion: wrappers, links, styled spans, marks and graphemes. */
#include <ctype.h>

#include "test_editor_session.h"

/* Backspace and Delete beside a paragraph break Enter left in a formatting wrapper (the
 * maintainer's document): Enter splits the wrapper (LANGUAGE §12: a blank line inside an
 * inline body is an error), each space and the later paragraph's "v" are deleted alone, Backspace
 * before "v" and Delete after "H" join the paragraphs and the two wrappers back into one, a
 * selection across the break deletes into one wrapper, each equal to a cold compile, one Undo step
 * each, Undo and Redo exact, the caret where the deletion was. Logical: "Hej med dig. H" 0-14
 * (spaces at 7 and 12), "vordan går?" from 14. As the session's default and as the worker runs
 * it. */
static bool wrapper_break_deletion(void)
{
#define WB(body) "\\paginate(text){Hej med\\strong{" body "}ordan g\xc3\xa5r?}\n"
#define BROKEN(left, right) WB(left "}\n\n\\strong{" right)

    static const struct
    {
        size_t at;
        bool after, forward;
        const char *expected;
        size_t caret;
    } keys[] = {
        {8, true, false, BROKEN("dig. H", "v"), 7},   {7, false, true, BROKEN("dig. H", "v"), 7},
        {13, true, false, BROKEN(" dig.H", "v"), 12}, {12, false, true, BROKEN(" dig.H", "v"), 12},
        {14, false, false, WB(" dig. Hv"), 14},       {14, true, true, WB(" dig. Hv"), 14},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        litryn_live_native_policy worker = worker_policy(false);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2031, &policy,
                                                      WB(" dig. Hv"), strlen(WB(" dig. Hv")), NULL,
                                                      0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        /* Enter between "H" and "v" closes the wrapper before the break and reopens it after. */
        litryn_live_edit_target at;
        CHECK(stop_target(session, 14, true, &at));
        litryn_editor_command enter = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &enter, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(bytes_are(session, BROKEN(" dig. H", "v")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        const size_t steps = litryn_editor_session_history(session).steps;
        for (size_t k = 0; k < sizeof(keys) / sizeof(*keys); ++k)
        {
            case_line = (int)k;
            bool committed = false;
            CHECK(stop_target(session, keys[k].at, keys[k].after, &at));
            CHECK(key_delete(session, at, keys[k].forward, sequence++, &committed));
            if (!committed)
                fprintf(stderr, "wrapper break deletion: key %zu refused\n", k);
            CHECK(committed && bytes_are(session, keys[k].expected));
            CHECK(litryn_editor_session_history(session).steps == steps + 1);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            size_t caret = 0;
            CHECK(caret_logical(session, &caret));
            if (caret != keys[k].caret)
                fprintf(stderr, "wrapper break deletion: key %zu caret %zu\n", k, caret);
            CHECK(caret == keys[k].caret);
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, BROKEN(" dig. H", "v")));
            CHECK(undo_step(session, sequence++, true, &report) &&
                  bytes_are(session, keys[k].expected));
            CHECK(undo_step(session, sequence++, false, &report) &&
                  bytes_are(session, BROKEN(" dig. H", "v")));
        }
        /* "v" alone empties its wrapper, which goes with it, as in one paragraph: the caret at
         * the later paragraph's start, one Undo step back to the bytes before. */
        bool committed = false;
        CHECK(stop_target(session, 15, true, &at));
        CHECK(key_delete(session, at, false, sequence++, &committed) && committed);
        CHECK(bytes_are(session,
                        "\\paginate(text){Hej med\\strong{ dig. H}\n\nordan g\xc3\xa5r?}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        {
            size_t caret = 0;
            CHECK(caret_logical(session, &caret) && caret == 14);
        }
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, BROKEN(" dig. H", "v")));
        /* A selection across the break: "H" through "v". */
        CHECK(range_edit(session, 13, false, 15, true, "", false, sequence++, &committed) &&
              committed && bytes_are(session, WB(" dig. ")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, BROKEN(" dig. H", "v")));
        /* Typing over a selection: in one paragraph it replaces; across the break the two
         * paragraphs become one holding the typed text, the caret after it, as across root
         * paragraphs. */
        CHECK(range_edit(session, 8, false, 10, true, "X", false, sequence++, &committed) &&
              committed && bytes_are(session, BROKEN(" Xg. H", "v")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, BROKEN(" dig. H", "v")));
        CHECK(range_edit(session, 13, false, 15, true, "X", false, sequence++, &committed) &&
              committed && bytes_are(session, WB(" dig. X")));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        {
            size_t caret = 0;
            CHECK(caret_logical(session, &caret) && caret == 14);
        }
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, BROKEN(" dig. H", "v")));
        CHECK(undo_step(session, sequence++, true, &report) && bytes_are(session, WB(" dig. X")));
        CHECK(undo_step(session, sequence++, false, &report) &&
              bytes_are(session, BROKEN(" dig. H", "v")));
        /* A deletion aimed at the revision before is refused, the bytes kept. */
        CHECK(stop_target(session, 14, false, &at));
        litryn_editor_command stale = {.sequence = sequence++,
                                       .revision =
                                           litryn_editor_session_state(session).revision - 1,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        CHECK(litryn_editor_session_execute(session, &stale, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
        CHECK(bytes_are(session, BROKEN(" dig. H", "v")));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
#undef WB
#undef BROKEN
    /* Other wrappers, nested ones, CRLF and a \block around, each from the source as Enter
     * writes it: Backspace before the later paragraph's first character joins the paragraphs and
     * the wrappers of one kind on both sides (Delete at the earlier one's end alike); deleting it
     * alone keeps the break and drops its emptied wrapper. */
#define WP "\\paginate(text){"

    static const struct
    {
        const char *source;
        size_t at;
        bool after, forward;
        const char *expected; /* NULL: refused. */
    } rows[] = {
        {WP "Hej med\\emph{ dig. H}\n\n\\emph{vo}rdan}\n", 14, false, false,
         WP "Hej med\\emph{ dig. Hvo}rdan}\n"},
        {WP "Hej med\\strike{ dig. H}\n\n\\strike{vo}rdan}\n", 14, true, true,
         WP "Hej med\\strike{ dig. Hvo}rdan}\n"},
        /* A prose script, split as a fixed wrapper, joins back as one. */
        {WP "Hej med^{ dig. H}\n\n^{vo}rdan}\n", 14, false, false, WP "Hej med^{ dig. Hvo}rdan}\n"},
        /* Spans as Enter splits them: a space deleted as in one paragraph; Backspace or Delete
         * across the break joins the halves back as one where their headers are the same bytes,
         * as fixed wrappers of one kind; other headers stay apart. */
        {WP "Hej med\\underline{ dig. H}\n\n\\underline{v}ordan}\n", 14, false, false,
         WP "Hej med\\underline{ dig. Hv}ordan}\n"},
        {WP "Hej med\\underline{ dig. H}\n\n\\underline{v}ordan}\n", 13, true, true,
         WP "Hej med\\underline{ dig.\\space}\n\n\\underline{v}ordan}\n"},
        {WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. H}\n\n\\color((r: 160, g: 40, b: "
            "20)){v}ordan}\n",
         14, true, true, WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. Hv}ordan}\n"},
        {WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. H}\n\n\\color((r: 160, g: 40, b: "
            "20)){vo}rdan}\n",
         15, true, false,
         WP "Hej med\\color((r: 160, g: 40, b: 20)){ dig. H}\n\n\\color((r: 160, g: 40, b: "
            "20)){o}rdan}\n"},
        {WP "Hej med\\format(font-weight:700){ dig. H}\n\n\\format(font-weight:700){v}ordan}\n", 14,
         false, false, WP "Hej med\\format(font-weight:700){ dig. Hv}ordan}\n"},
        {"\\style(lean,font-size:11pt)\n" WP "it \\format(lean){in h}\n\n\\format(lean){er own "
         "hand}.}\n",
         7, false, false,
         "\\style(lean,font-size:11pt)\n" WP "it \\format(lean){in her own hand}.}\n"},
        {"\\style(lean,font-size:11pt)\n" WP "it \\format(lean){in h}\r\n\r\n\\format(lean){er own "
         "hand}.}\r\n",
         7, true, true,
         "\\style(lean,font-size:11pt)\n" WP "it \\format(lean){in her own hand}.}\r\n"},
        {WP "Hej med\\format(font-weight:700){ dig. H}\n\n\\format(font-weight: 700){v}ordan}\n",
         14, false, false,
         WP "Hej med\\format(font-weight:700){ dig. H}\\format(font-weight: 700){v}ordan}\n"},
        {WP "Ab \\strong{cd \\underline{ef}}\n\n\\strong{\\underline{gh} ij} kl}\n", 8, false,
         false, WP "Ab \\strong{cd \\underline{efgh} ij} kl}\n"},
        {WP "Ab \\strong{cd \\emph{ef}}\n\n\\strong{\\emph{gh} ij} kl}\n", 8, false, false,
         WP "Ab \\strong{cd \\emph{efgh} ij} kl}\n"},
        {WP "Hej med\\strong{ dig. H}\r\n\r\n\\strong{v}ordan}\r\n", 14, false, false,
         WP "Hej med\\strong{ dig. Hv}ordan}\r\n"},
        /* Different kinds stay apart. */
        {WP "Hej med\\strong{ dig. H}\n\n\\emph{v}ordan}\n", 14, false, false,
         WP "Hej med\\strong{ dig. H}\\emph{v}ordan}\n"},
        /* In a \\block's body too, nested and Delete alike. */
        {WP "\\block{x \\strong{ab}\n\n\\strong{cd} y}}\n", 4, false, false,
         WP "\\block{x \\strong{abcd} y}}\n"},
        {WP "\\block{x \\strong{ab}\n\n\\strong{cd} y}}\n", 4, true, true,
         WP "\\block{x \\strong{abcd} y}}\n"},
        {WP "\\block{x \\emph{\\strike{ab}}\n\n\\emph{\\strike{cd}} y}}\n", 4, false, false,
         WP "\\block{x \\emph{\\strike{abcd}} y}}\n"},
        /* Spans of one header in a \\block's body, and prose scripts, Backspace and Delete. */
        {"\\style(lean,font-size:11pt)\n" WP "\\block{x \\format(lean){ab}\n\n\\format(lean){cd} "
         "y}}\n",
         4, false, false,
         "\\style(lean,font-size:11pt)\n" WP "\\block{x \\format(lean){abcd} y}}\n"},
        {WP "\\block{x \\underline{ab}\n\n\\underline{cd} y}}\n", 4, true, true,
         WP "\\block{x \\underline{abcd} y}}\n"},
        {WP "\\block{x \\strong{\\color((r: 160, g: 40, b: 20)){ab}}\n\n\\strong{\\color((r: 160, "
            "g: 40, b: 20)){cd}} "
            "y}}\n",
         4, false, false, WP "\\block{x \\strong{\\color((r: 160, g: 40, b: 20)){abcd}} y}}\n"},
        {WP "\\block{x ^{ab}\n\n^{cd} y}}\n", 4, false, false, WP "\\block{x ^{abcd} y}}\n"},
        /* EDITOR_GUIDE "Named story text styles": the caption's span split and joined. */
        {"\\style(caption,font-size:18pt,italic:true)\n" WP "\\block(composer:line){"
         "\\format(caption){A sh}\n\n\\format(caption){ort} \\emph{caption} uses it.}}\n",
         4, false, false,
         "\\style(caption,font-size:18pt,italic:true)\n" WP "\\block(composer:line){"
         "\\format(caption){A short} \\emph{caption} uses it.}}\n"},
        /* EDITOR_GUIDE "Named story text styles": the caption's \\emph split by Enter. */
        {"\\style(caption,font-size:18pt,italic:true)\n" WP
         "\\block(composer:line){\\format(caption){A short} \\emph{cap}\n\n\\emph{tion} uses "
         "it.}}\n",
         11, false, false,
         "\\style(caption,font-size:18pt,italic:true)\n" WP
         "\\block(composer:line){\\format(caption){A short} \\emph{caption} uses it.}}\n"},
        /* There, as at the root, wrappers of different kinds, a span beside a wrapper and spans
         * of different headers join their paragraphs and stay apart, and so does a wrapper beside
         * plain text, Backspace and Delete. */
        {WP "\\block{x \\strong{ab}\n\n\\emph{cd} y}}\n", 4, false, false,
         WP "\\block{x \\strong{ab}\\emph{cd} y}}\n"},
        {WP "\\block{x \\strong{ab}\n\n\\emph{cd} y}}\n", 4, true, true,
         WP "\\block{x \\strong{ab}\\emph{cd} y}}\n"},
        {WP "\\block{x \\strong{ab}\n\ncd y}}\n", 4, false, false,
         WP "\\block{x \\strong{ab}cd y}}\n"},
        {WP "\\block{x ab\n\n\\emph{cd} y}}\n", 4, true, true, WP "\\block{x ab\\emph{cd} y}}\n"},
        {WP "\\block{x \\underline{ab}\n\n\\strong{\\emph{cd}} y}}\n", 4, false, false,
         WP "\\block{x \\underline{ab}\\strong{\\emph{cd}} y}}\n"},
        {"\\style(lean,font-size:11pt)\n" WP "\\block{x \\format(lean){ab}\n\n\\underline{cd} "
         "y}}\n",
         4, true, true,
         "\\style(lean,font-size:11pt)\n" WP "\\block{x \\format(lean){ab}\\underline{cd} y}}\n"},
        /* EDITOR_GUIDE "Named story text styles": the caption's span and \\emph apart. */
        {"\\style(caption,font-size:18pt,italic:true)\n" WP "\\block(composer:line){"
         "\\format(caption){A short}\n\n\\emph{caption} uses it.}}\n",
         7, false, false,
         "\\style(caption,font-size:18pt,italic:true)\n" WP "\\block(composer:line){"
         "\\format(caption){A short}\\emph{caption} uses it.}}\n"},
        /* Nested pairs join while they match, the rest stay apart. */
        {WP "\\block{x \\strong{\\emph{ab}}\n\n\\strong{\\strike{cd}} y}}\n", 4, false, false,
         WP "\\block{x \\strong{\\emph{ab}\\strike{cd}} y}}\n"},
        /* Emptying a wrapper removes it, as in one paragraph (`Hej \\strong{v}ordan` alike). */
        {WP "Hej med\\strong{ dig. H}\n\n\\strong{v}ordan}\n", 15, false, false,
         WP "Hej med\\strong{ dig. H}\n\nordan}\n"},
        {WP "Hej \\strong{v}ordan}\n", 5, true, false, WP "Hej ordan}\n"},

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
                      test_allocator_make(&memory), 2032, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            litryn_live_edit_target at;
            bool committed = false;
            CHECK(stop_target(session, rows[row].at, rows[row].after, &at));
            CHECK(key_delete(session, at, rows[row].forward, 1, &committed));
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "wrapper break deletion: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                      equals_cold(session, &report) && composes_cold(session));
                CHECK(settled_caret(session, &at));
                CHECK(undo_step(session, 2, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef WP
    puts("PASS Backspace and Delete inside a wrapper across its paragraph break delete as "
         "written and join its paragraphs back, as the session's default and as the worker runs "
         "it, equal to cold");
    return true;
}

/* The formats that turn each mark of the set `toggled` over from what `before` has of it, in
 * `out`; how many. */
static size_t marks_turned(unsigned toggled, unsigned before, litryn_editor_typing_format out[6])
{
    size_t count = 0;
    for (unsigned k = 0; k <= LITRYN_AUTHORED_WRAPPER_UNDERLINE; ++k)
    {
        if (toggled & (1u << k))
        {
            out[count++] = (litryn_editor_typing_format){.kind = LITRYN_EDITOR_TYPING_MARK,
                                                         .wrapper = (litryn_authored_wrapper_kind)k,
                                                         .on = !(before & (1u << k))};
        }
    }
    return count;
}

/* `text` typed in the typing run `typing` at the caret the last edit left, with the `count`
 * formats chosen there. */
static bool type_formats_at_settled(litryn_editor_session *session, const char *text,
                                    size_t sequence, litryn_u64 typing,
                                    const litryn_editor_typing_format *formats, size_t count)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_edit_target at;
    CHECK(settled_caret(session, &at));
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .typing = typing,
                               .target = at,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .formats = formats,
                               .format_count = count,
                               .text = text,
                               .length = strlen(text)};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

static bool type_run_at_settled(litryn_editor_session *session, const char *text, size_t sequence,
                                litryn_u64 typing)
{
    return type_formats_at_settled(session, text, sequence, typing, NULL, 0);
}

/* What the edit that made the session's revision left its caret, as a client names it. */
static litryn_editor_typing_format left_there(const litryn_editor_session *session)
{
    return (litryn_editor_typing_format){.kind = LITRYN_EDITOR_TYPING_KEPT,
                                         .revision = litryn_editor_session_state(session).revision};
}

/* A deletion that takes formatting away with all of its text leaves it to its caret (EDITING
 * "Formats an edit leaves"). In `a\W{b}d`, Backspace or Delete on `b`, or a selection of it
 * deleted, leaves `ad`; text typed with what that left is written in the wrapper again
 * (`a\W{Zy}d`), the caret going on inside it; typed without it (the caret moved and came back) it
 * is plain (`aZyd`). A link goes with its target and is not left. Each equal to cold; one Undo
 * takes the typed word back to `ad`, another restores `b`, Redo exact. */
static bool kept_style_typing(void)
{
#define KS_DOC(body) "\\style(lean,font-size:11pt)\n\\paginate(text){" body "}\n"

    static const struct
    {
        const char *open, *close;
        bool kept;
    } wrappers[] = {
        {"\\strong{", "}", true},         {"\\color((r: 160, g: 40, b: 20)){", "}", true},
        {"\\format(lean){", "}", true},   {"^{", "}", true},
        {"\\emph{", "}", true},           {"\\strike{", "}", true},
        {"\\underline{", "}", true},      {"\\nobreak{", "}", true},
        {"\\strong{\\emph{", "}}", true}, {"\\link(\"https://example.org\"){", "}", false},
    };

    enum
    {
        BACKSPACE,
        DELETE,
        SELECTION,
        MOVED,
        STEP_COUNT
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t w = 0; w < sizeof(wrappers) / sizeof(*wrappers); ++w)
        {
            for (int step = 0; step < STEP_COUNT; ++step)
            {
                case_line = (int)(w * STEP_COUNT + (size_t)step);
                const bool kept = wrappers[w].kept && step != MOVED;
                char source[256], typed[256];
                snprintf(source, sizeof(source), KS_DOC("a%sb%sd"), wrappers[w].open,
                         wrappers[w].close);
                if (kept)
                {
                    snprintf(typed, sizeof(typed), KS_DOC("a%sZy%sd"), wrappers[w].open,
                             wrappers[w].close);
                }
                else
                {
                    snprintf(typed, sizeof(typed), KS_DOC("aZyd"));
                }
                litryn_live_native_policy worker = worker_policy(false);
                test_allocator_state memory = {0};
                litryn_live_policy policy = session_policy();
                policy.editable = true;
                if (mode)
                {
                    policy.native = &worker;
                }
                litryn_editor_session *session;
                CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2035,
                                                              &policy, source, strlen(source), NULL,
                                                              0, NULL, &session) == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                size_t sequence = 1;
                bool committed = false;
                litryn_live_edit_target at;
                const litryn_u64 run = 7;
                if (step == SELECTION)
                {
                    CHECK(range_edit_run(session, 1, false, 2, true, "", false, sequence++, run,
                                         &committed));
                }
                else
                {
                    CHECK(stop_target(session, step == DELETE ? 1 : 2, step != DELETE, &at));
                    CHECK(key_delete_run(session, at, step == DELETE, sequence++, run, &committed));
                }
                CHECK(committed && bytes_are(session, KS_DOC("ad")));
                const litryn_u64 typing = step == MOVED ? run + 1 : run;
                const litryn_editor_typing_format left = left_there(session);
                CHECK(type_formats_at_settled(session, "Z", sequence++, typing, &left,
                                              step != MOVED));
                CHECK(type_run_at_settled(session, "y", sequence++, typing));
                if (!bytes_are(session, typed))
                {
                    size_t length = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "kept style: %s step %d typed %.*s\n", wrappers[w].open, step,
                            (int)length, (const char *)bytes);
                }
                CHECK(bytes_are(session, typed));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, KS_DOC("ad")));
                CHECK(undo_step(session, sequence++, false, &report) && bytes_are(session, source));
                CHECK(undo_step(session, sequence++, true, &report) &&
                      bytes_are(session, KS_DOC("ad")));
                CHECK(undo_step(session, sequence++, true, &report) && bytes_are(session, typed));
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }
    puts("PASS text typed with what Backspace, Delete or a selection's deletion left, a wrapper it "
         "took away with all of its text, is written in that again, nested ones too, the caret "
         "going on inside it; typed after the caret moved, or where a link went, it is plain; as "
         "the session's default and as the worker runs it, equal to cold, one Undo step");
#undef KS_DOC
    return true;
}

/* The marks text typed at the caret `at` with the `count` formats takes, as the toolbar reads them:
 * a set of `1u << litryn_authored_wrapper_kind`. */
static bool caret_marks(litryn_editor_session *session, litryn_live_edit_target at,
                        const litryn_editor_typing_format *formats, size_t count, unsigned *marks)
{
    static const char before[] = "\"marks\":";
    const litryn_editor_command c = {.target = at, .formats = formats, .format_count = count};
    litryn_vector json;
    CHECK(litryn_editor_session_paragraph_fields(session, &c, 16384, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *const told = strstr(json.data, before);
    CHECK(told);
    *marks = (unsigned)strtoul(told + sizeof(before) - 1, NULL, 10);
    litryn_vector_destroy(&json);
    return true;
}

static bool holds_bytes(litryn_editor_session *session, const char *expected)
{
    size_t length = 0;
    const unsigned char *const bytes = litryn_editor_session_bytes(session, &length);
    return length == strlen(expected) && !memcmp(bytes, expected, length);
}

/* Text typed at a caret where formats were turned on or off (EDITING "Formats at a caret"): `Z`
 * typed with them, then `y` in the same run, which goes on in them. The toolbar's marks at the
 * caret are read before, and after both letters are those with the formats turned; equal to cold;
 * one Undo takes both letters, Redo exact. Nothing is written until text is typed. */
static bool caret_formats(void)
{
    enum
    {
        B = 1u << LITRYN_AUTHORED_WRAPPER_STRONG,
        I = 1u << LITRYN_AUTHORED_WRAPPER_EMPHASIS,
        S = 1u << LITRYN_AUTHORED_WRAPPER_STRIKE,
        UP = 1u << LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT,
        LOW = 1u << LITRYN_AUTHORED_WRAPPER_SUBSCRIPT,
        U = 1u << LITRYN_AUTHORED_WRAPPER_UNDERLINE
    };

    static const struct
    {
        unsigned toggled;
        const char *source, *typed; /* The caret's byte marked `[`. */
    } rows[] = {
        {B, "a[d", "a\\strong{Zy}d"},
        {I, "a[d", "a\\emph{Zy}d"},
        {S, "a[d", "a\\strike{Zy}d"},
        {U, "a[d", "a\\underline{Zy}d"},
        {UP, "a[d", "a^{Zy}d"},
        {LOW, "a[d", "a_{Zy}d"},
        {B | I, "a[d", "a\\emph{\\strong{Zy}}d"},
        /* Off inside a wrapper parts it; at its edge nothing is parted. */
        {B, "a\\strong{b[c}d", "a\\strong{b}Zy\\strong{c}d"},
        {B, "a\\strong{bc[}d", "a\\strong{bc}Zyd"},
        {B, "a\\strong{[bc}d", "aZy\\strong{bc}d"},
        {B, "a\\strong{\\emph{b[c}}d", "a\\strong{\\emph{b}}\\emph{Zy}\\strong{\\emph{c}}d"},
        {I, "a\\strong{\\emph{b[c}}d", "a\\strong{\\emph{b}Zy\\emph{c}}d"},
        {I, "a\\strong{b[c}d", "a\\strong{b\\emph{Zy}c}d"},
        {LOW, "a^{b[c}d", "a^{b}_{Zy}^{c}d"},
        /* Off where a style or a heading sets the mark. */
        {B, "\\heading{a[b}", "\\heading{a\\format(font-weight: 400){Zy}b}"},
        {B, "\\format(bold){a[b}", "\\format(bold){a\\format(font-weight: 400){Zy}b}"},
        /* A link is never parted. */
        {B, "a\\link(\"https://x.org\"){b[c}d", "a\\link(\"https://x.org\"){b\\strong{Zy}c}d"},
        {B, "\\strong{a\\link(\"https://x.org\"){b[c}d}",
         "\\strong{a\\link(\"https://x.org\"){b\\format(font-weight: 400){Zy}c}d}"},
        /* Where no text stands yet. */
        {B, "a\n\n[\\blankline\n\nb", "a\n\n\\strong{Zy}\n\nb"},
        {B, "a\n\n\\heading{[}\n\nb", "a\n\n\\heading{\\format(font-weight: 400){Zy}}\n\nb"},
        {I, "a\n\n\\heading{[}\n\nb", "a\n\n\\heading{\\emph{Zy}}\n\nb"},
        {B, "\\list{\\item{[}}", "\\list{\\item{\\strong{Zy}}}"},
        {B, "[", "\n\\strong{Zy}\n"},
        {B, "\\table{\\row{a[|b}}", "\\table{\\row{a\\strong{Zy}|b}}"},
        {B, "\\table{\\row{\\cell{[}|b}}", "\\table{\\row{\\cell{\\strong{Zy}}|b}}"},
        /* At the paragraph's end, after a comment's line, and after a bare command. */
        {B, "a\n-- c\nb[", "a\n-- c\nb\\strong{Zy}"},
        {B, "a \\tab[ d", "a \\tab\\strong{Zy} d"},
    };

    static const char head[] = "\\style(bold, font-weight: 700)\n\\paginate(text){";
    bool passed = true;
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            char source[512], typed[512];
            const char *mark = strchr(rows[row].source, '[');
            const size_t at_byte = sizeof(head) - 1 + (size_t)(mark - rows[row].source);
            snprintf(source, sizeof(source), "%s%.*s%s}\n", head, (int)(mark - rows[row].source),
                     rows[row].source, mark + 1);
            snprintf(typed, sizeof(typed), "%s%s}\n", head, rows[row].typed);
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2041,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            litryn_live_edit_target at;
            unsigned before = 0, after = 0;
            const char *wrong = NULL;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            if (!byte_stop(session, at_byte, &at))
            {
                wrong = "no caret";
            }
            else
            {
                litryn_editor_typing_format formats[6];
                CHECK(caret_marks(session, at, NULL, 0, &before) && bytes_are(session, source));
                const litryn_editor_command c = {
                    .sequence = 1,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                    .typing = 5,
                    .target = at,
                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                    .formats = formats,
                    .format_count = marks_turned(rows[row].toggled, before, formats),
                    .text = "Z",
                    .length = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                {
                    wrong = "refused";
                }
            }
            if (!wrong)
            {
                CHECK(type_run_at_settled(session, "y", 2, 5));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                CHECK(settled_caret(session, &at) && caret_marks(session, at, NULL, 0, &after));
                unsigned expected = before ^ rows[row].toggled;
                expected &= rows[row].toggled & LOW ? ~(unsigned)UP : ~0u;
                wrong =
                    !holds_bytes(session, typed)     ? "other bytes"
                    : after != expected              ? "other marks"
                    : !equals_cold(session, &report) ? "differs from cold"
                    : !undo_step(session, 3, false, &report) || !bytes_are(session, source) ? "Undo"
                    : !undo_step(session, 4, true, &report) || !bytes_are(session, typed)   ? "Redo"
                                                                                            : NULL;
            }
            if (wrong)
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "caret formats: mode %d, %s, %x: %s: marks %x then %x, %.*s\n",
                        mode, rows[row].source, rows[row].toggled, wrong, before, after,
                        (int)length, (const char *)bytes);
                passed = false;
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }

    /* With what a deletion left there, the marks are those it took (EDITING "Formats an edit
     * leaves"), and turning one leaves the others. */
    static const struct
    {
        unsigned toggled;
        const char *typed, *composed;
    } kept[] = {{0, "a\\strong{\\emph{Zy}}d", "a\\strong{\\emph{Zy}}\\emph{\xc3\xa9}d"},
                {B, "a\\emph{Zy}d", "a\\emph{Zy\\strong{\xc3\xa9}}d"},
                {B | I, "aZyd", "aZy\\strong{\xc3\xa9}d"},
                {U, "a\\strong{\\emph{\\underline{Zy}}}d",
                 "a\\strong{\\emph{\\underline{Zy}}}\\emph{\\underline{\xc3\xa9}}d"}};

    for (size_t row = 0; row < sizeof(kept) / sizeof(*kept); ++row)
    {
        static const char source[] = "\\paginate(text){a\\strong{\\emph{b}}d}\n";
        char typed[128];
        snprintf(typed, sizeof(typed), "\\paginate(text){%s}\n", kept[row].typed);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        litryn_live_report report;
        litryn_live_edit_target at;
        bool committed = false;
        unsigned marks = 0;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2042, &policy,
                                                      source, strlen(source), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(stop_target(session, 2, true, &at) &&
              key_delete_run(session, at, false, 1, 5, &committed) && committed &&
              bytes_are(session, "\\paginate(text){ad}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              settled_caret(session, &at));
        litryn_editor_typing_format formats[7] = {left_there(session)};
        CHECK(caret_marks(session, at, formats, 1, &marks) && marks == (B | I));
        CHECK(caret_marks(session, at, NULL, 0, &marks) && marks == 0);
        CHECK(type_formats_at_settled(session, "Z", 2, 5, formats,
                                      1 + marks_turned(kept[row].toggled, B | I, formats + 1)) &&
              type_run_at_settled(session, "y", 3, 5));
        if (!holds_bytes(session, typed))
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "caret formats after a deletion, %x: %.*s\n", kept[row].toggled,
                    (int)length, (const char *)bytes);
            passed = false;
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        /* A composition's commit, of no typing run. */
        snprintf(typed, sizeof(typed), "\\paginate(text){%s}\n", kept[row].composed);
        CHECK(settled_caret(session, &at) && caret_marks(session, at, NULL, 0, &marks) &&
              type_formats_at_settled(session, "\xc3\xa9", 4, 0, formats,
                                      marks_turned(B, marks, formats)) &&
              bytes_are(session, typed));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    CHECK(passed);
    puts("PASS text typed at a caret takes the formats turned on and off there, the wrapper it "
         "stands in parted or extended, a style's mark cleared, and typing goes on in them; as the "
         "session's default and as the worker runs it, equal to cold, one Undo step");
    return true;
}

/* One of a row's `steps` at the caret the one before it left, or first at byte `at`: E Enter, B
 * Backspace, C the paragraph centred, P `p` and its paragraph's end pasted. */
static bool step_made(litryn_editor_session *session, char step, const size_t *at, size_t sequence,
                      litryn_editor_receipt *receipt)
{
    litryn_live_report report;
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .action = step == 'E'   ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                         : step == 'B' ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                       : LITRYN_LIVE_EDIT_REPLACE_RANGE};
    if (step == 'P')
    {
        c.text = "p" LITRYN_EDIT_PARAGRAPH_BREAK;
        c.length = strlen(c.text);
    }
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(at ? byte_stop(session, *at, &c.target) : settled_caret(session, &c.target));
    if (step == 'C')
    {
        c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
        c.format_visual = true;
        c.composition_field = LITRYN_COMPOSITION_ALIGNMENT;
        c.composition_amount = 2;
    }
    CHECK(litryn_editor_session_execute(session, &c, receipt) == LITRYN_OK &&
          receipt->status == LITRYN_OK && receipt->update.committed);
    return true;
}

/* What an edit left its caret is written round text typed there after others that leave the caret
 * nothing of their own (EDITING "Formats an edit leaves"): each step of a row, then `text` typed
 * with what the last of them that left something did, and `y`; as typing, and as the text of no
 * typing run that a composition commits or a paste brings. Named after a later edit left other
 * formats, it is of no text. */
static bool formats_left(void)
{
    static const struct
    {
        const char *source; /* The caret's byte marked `[`. */
        const char *steps, *text, *typed;
    } rows[] = {
        {"\\strong{a[}", "E", "Z", "\\strong{a}\n\n\\strong{Zy}"},
        {"\\strong{a[}", "EE", "Z", "\\strong{a}\n\n\\blankline\n\n\\strong{Zy}"},
        {"\\strong{a[}", "EC", "Z", "\\strong{a}\n\n\\align(center){\\strong{Zy}}"},
        {"\\strong{a[}", "P", "Z", "\\strong{ap}\n\n\\strong{Zy}"},
        /* A literal body is left in braces, which text is spelled for. */
        {"a\\strong[[b[]]d", "B", "{", "a\\strong{\\{y}d"},
        {"\\strong[[a[]]", "E", "{", "\\strong[[a]]\n\n\\strong{\\{y}"},
    };

    static const char head[] = "\\paginate(text){";
    bool passed = true;
    for (int run = 0; run < 2; ++run)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            char source[256], typed[256];
            const char *const mark = strchr(rows[row].source, '[');
            const char *const caret = mark[1] == '[' ? strchr(mark + 2, '[') : mark;
            const int before = (int)(caret - rows[row].source);
            const size_t at = sizeof(head) - 1 + (size_t)before;
            snprintf(source, sizeof(source), "%s%.*s%s}\n", head, before, rows[row].source,
                     caret + 1);
            snprintf(typed, sizeof(typed), "%s%s}\n", head, rows[row].typed);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2044,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            litryn_editor_typing_format left = {0};
            size_t sequence = 1;
            for (const char *step = rows[row].steps; *step; ++step)
            {
                litryn_editor_receipt receipt;
                CHECK(step_made(session, *step, step == rows[row].steps ? &at : NULL, sequence++,
                                &receipt));
                left = receipt.formats_kept ? left_there(session) : left;
            }
            const litryn_u64 typing = run ? 5 : 0;
            CHECK(left.revision &&
                  type_formats_at_settled(session, rows[row].text, sequence++, typing, &left, 1));
            CHECK(type_run_at_settled(session, "y", sequence++, typing));
            if (!holds_bytes(session, typed))
            {
                size_t length = 0;
                const unsigned char *const bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "%s after %s, run %d: %.*s\n", rows[row].source, rows[row].steps,
                        run, (int)length, (const char *)bytes);
                passed = false;
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            /* Both letters deleted leave their formats at another revision than the first did. */
            litryn_editor_receipt receipt = {0};
            for (size_t key = 0; key < 2; ++key)
            {
                CHECK(step_made(session, 'B', NULL, sequence++, &receipt));
            }
            passed =
                passed && receipt.formats_kept && left.revision != left_there(session).revision;
            CHECK(type_formats_at_settled(session, "w", sequence++, typing, &left, 1));
            static const char strong[] = "\\strong{w";
            size_t length = 0;
            const char *const bytes = (const char *)litryn_editor_session_bytes(session, &length);
            for (size_t i = 0; i + sizeof(strong) - 1 <= length; ++i)
            {
                CHECK(memcmp(bytes + i, strong, sizeof(strong) - 1) != 0);
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    CHECK(passed);
    puts(
        "PASS what Enter, a paste ending a paragraph or a deletion left its caret is written round "
        "the text typed there after a second Enter or a paragraph's setting too, spelled for its "
        "braces, equal to cold; a later one's takes its place");
    return true;
}

/* Every allocation of Enter, or of text typed at a caret in a turned format or in those an edit
 * left, fails in turn: every byte and the revision stay, the same edit then commits as it would
 * have, and nothing is left to free. */
static bool caret_format_allocations(void)
{
    static const struct
    {
        const char *source, *typed;
        size_t at;
        bool entered; /* Enter there first, Z typed with what it leaves. */
        size_t failing;
    } rows[] = {
        {"\\paginate(text){a\\strong{\\emph{bc}}d}\n",
         "\\paginate(text){a\\strong{\\emph{b}}\\emph{Z}\\strong{\\emph{c}}d}\n", 32, false, 0},
        {"\\paginate(text){}\n", "\\paginate(text){\n\\strong{Z}\n}\n", 16, false, 0},
        {"\\paginate(text){\\strong{a}}\n", "\\paginate(text){\\strong{a}\n\n\\strong{Z}}\n", 25,
         true, 0},
        {"\\paginate(text){\\strong{a}}\n", "\\paginate(text){\\strong{a}\n\n\\strong{Z}}\n", 25,
         true, 1},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        size_t sites = 0;
        for (bool failed = true; failed; ++sites)
        {
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2043, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_editor_typing_format format = {.kind = LITRYN_EDITOR_TYPING_MARK,
                                                  .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                                  .on = row != 0};
            size_t sequence = 1;
            for (size_t left = rows[row].entered ? 2 : 1; left--;)
            {
                litryn_live_report report;
                litryn_live_edit_target at;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY &&
                      (!left && rows[row].entered ? settled_caret(session, &at)
                                                  : byte_stop(session, rows[row].at, &at)));
                const litryn_u64 revision = litryn_editor_session_state(session).revision;
                char before[256];
                size_t length = 0;
                const unsigned char *const bytes = litryn_editor_session_bytes(session, &length);
                snprintf(before, sizeof(before), "%.*s", (int)length, (const char *)bytes);
                litryn_editor_command c = {.sequence = sequence++,
                                           .revision = revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .typing = left ? 0 : 5,
                                           .target = at,
                                           .action = left ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                          : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                           .formats = left ? NULL : &format,
                                           .format_count = !left,
                                           .text = left ? NULL : "Z",
                                           .length = !left};
                litryn_editor_receipt receipt = {0};
                const size_t failing = memory.attempts + sites + 1;
                memory.fail_on_attempt = left == rows[row].failing ? failing : 0;
                litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
                failed = left == rows[row].failing ? memory.attempts >= failing : failed;
                memory.fail_on_attempt = 0;
                if (r != LITRYN_OK || receipt.status != LITRYN_OK)
                {
                    CHECK(failed && litryn_editor_session_state(session).revision == revision &&
                          holds_bytes(session, before));
                    c.sequence = sequence++;
                    r = litryn_editor_session_execute(session, &c, &receipt);
                }
                CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed &&
                      receipt.formats_kept == (left != 0));
                format = left ? left_there(session) : format;
            }
            CHECK(bytes_are(session, rows[row].typed));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        CHECK(sites > 4);
        printf("PASS Enter and text typed in a turned format, case %zu: %zu allocations failing in "
               "turn, nothing changed, then committed\n",
               row, sites - 1);
    }
    return true;
}

/* Z typed at the caret the last edit left: where a deletion's caret stands, read from bytes. */
static bool type_at_settled(litryn_editor_session *session, size_t sequence)
{
    litryn_live_edit_target at;
    CHECK(settled_caret(session, &at));
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = at,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = "Z",
                               .length = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* The source bytes [from, to) of an ASCII source as the source pane reveals them, replaced by
 * `text`. */
static bool revealed_edit(litryn_editor_session *session, size_t from, size_t to, const char *text,
                          size_t sequence, bool *committed)
{
    const litryn_u64 revision = litryn_editor_session_state(session).revision;
    litryn_editor_command q = {.revision = revision, .from = from, .to = to};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(session, &q, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.has_selection);
    litryn_editor_command c = {.sequence = sequence,
                               .revision = revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = receipt.reveal,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = text,
                               .length = strlen(text)};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    return true;
}

/* A wrapper's edges and its emptying (EDITING "Inside fixed formatting"), for Strong, a colour,
 * a named format, a prose script, a link, Emphasis, Strike, Underline and \\nobreak, as the
 * session's default and as the
 * worker runs it. In `a\W{bc}d` (logical: "a" 0-1, "bc" 1-3, "d" 3-4): Delete after `a`, outside
 * the wrapper, deletes `b` and Backspace before `d` deletes `c`, the caret inside the wrapper,
 * where Z then goes; deleting all of its text, as a selection or one key on its last character,
 * deletes the wrapper, the caret where it stood; typing over all of it, a space too, keeps the
 * wrapper with the typed text, the caret after it. Each commit and Z equal to cold, each one Undo
 * step back to the exact bytes, Redo exact. */
static bool wrapper_edges_and_emptying(void)
{
#define WE_DOC(body) "\\style(lean,font-size:11pt)\n\\paginate(text){" body "}\n"

    /* Each wrapper's opening, through its `{`. */
    static const char *const wrappers[] = {
        "\\strong{",
        "\\color((r: 160, g: 40, b: 20)){",
        "\\format(lean){",
        "^{",
        "\\link(\"https://example.org\"){",
        "\\emph{",
        "\\strike{",
        "\\underline{",
        "\\nobreak{",
    };

    enum
    {
        DELETE_AFTER_A,
        BACKSPACE_BEFORE_D,
        SELECTION_DELETED,
        LAST_BACKSPACE,
        LAST_DELETE,
        TYPED_OVER,
        SPACE_OVER,
        STEP_COUNT
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t w = 0; w < sizeof(wrappers) / sizeof(*wrappers); ++w)
        {
            for (int step = 0; step < STEP_COUNT; ++step)
            {
                case_line = (int)(w * STEP_COUNT + (size_t)step);
                const char *open = wrappers[w];
                const bool single = step == LAST_BACKSPACE || step == LAST_DELETE;
                char source[256], expected[256], typed[256];
                snprintf(source, sizeof(source), WE_DOC("a%s%s}d"), open, single ? "b" : "bc");
                switch (step)
                {
                    case DELETE_AFTER_A:
                        snprintf(expected, sizeof(expected), WE_DOC("a%sc}d"), open);
                        snprintf(typed, sizeof(typed), WE_DOC("a%sZc}d"), open);
                        break;
                    case BACKSPACE_BEFORE_D:
                        snprintf(expected, sizeof(expected), WE_DOC("a%sb}d"), open);
                        snprintf(typed, sizeof(typed), WE_DOC("a%sbZ}d"), open);
                        break;
                    case TYPED_OVER:
                        snprintf(expected, sizeof(expected), WE_DOC("a%sx}d"), open);
                        snprintf(typed, sizeof(typed), WE_DOC("a%sxZ}d"), open);
                        break;
                    case SPACE_OVER:
                        snprintf(expected, sizeof(expected), WE_DOC("a%s }d"), open);
                        snprintf(typed, sizeof(typed), WE_DOC("a%s Z}d"), open);
                        break;
                    default:
                        snprintf(expected, sizeof(expected), WE_DOC("ad"));
                        snprintf(typed, sizeof(typed), WE_DOC("aZd"));
                        break;
                }
                litryn_live_native_policy worker = worker_policy(false);
                test_allocator_state memory = {0};
                litryn_live_policy policy = session_policy();
                policy.editable = true;
                if (mode)
                {
                    policy.native = &worker;
                }
                litryn_editor_session *session;
                CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2033,
                                                              &policy, source, strlen(source), NULL,
                                                              0, NULL, &session) == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                size_t sequence = 1;
                bool committed = false;
                litryn_live_edit_target at;
                switch (step)
                {
                    case DELETE_AFTER_A:
                        CHECK(stop_target(session, 1, true, &at));
                        CHECK(key_delete(session, at, true, sequence++, &committed));
                        break;
                    case BACKSPACE_BEFORE_D:
                        CHECK(stop_target(session, 3, false, &at));
                        CHECK(key_delete(session, at, false, sequence++, &committed));
                        break;
                    case SELECTION_DELETED:
                        CHECK(range_edit(session, 1, false, 3, true, "", false, sequence++,
                                         &committed));
                        break;
                    case LAST_BACKSPACE:
                        CHECK(stop_target(session, 2, true, &at));
                        CHECK(key_delete(session, at, false, sequence++, &committed));
                        break;
                    case LAST_DELETE:
                        CHECK(stop_target(session, 1, false, &at));
                        CHECK(key_delete(session, at, true, sequence++, &committed));
                        break;
                    case TYPED_OVER:
                    case SPACE_OVER:
                        CHECK(range_edit(session, 1, false, 3, true, step == SPACE_OVER ? " " : "x",
                                         false, sequence++, &committed));
                        break;
                }
                if (!committed)
                {
                    fprintf(stderr, "wrapper edges: %s step %d refused\n", open, step);
                }
                CHECK(committed);
                CHECK(bytes_are(session, expected));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(type_at_settled(session, sequence++));
                if (!bytes_are(session, typed))
                {
                    size_t length = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "wrapper edges: %s step %d typed %.*s\n", open, step,
                            (int)length, (const char *)bytes);
                }
                CHECK(bytes_are(session, typed));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, sequence++, false, &report) &&
                      bytes_are(session, expected));
                CHECK(undo_step(session, sequence++, false, &report) && bytes_are(session, source));
                CHECK(undo_step(session, sequence++, true, &report) &&
                      bytes_are(session, expected));
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }

    /* All of a wrapper's text selected (between the markers) and deleted where its paragraph
     * ends at a line end or in a \\block's body: the wrapper goes, a whole paragraph leaving
     * `\\blankline`, the space before it that would end its paragraph going along; a space the
     * wrapper holds inside a paragraph stays in it; a line end before a forced break is kept
     * (EDITING "The general edit", "The space beside a deletion"). */
    static const struct
    {
        const char *source, *expected; /* NULL: refused */
    } rows[] = {
        {"a\\strong{[bc]}\n\nd", "a\n\nd"},
        {"a\\strong{[bc]}\nd", "a\nd"},
        {"\\block{ab\n\n\\strong{[cd]}\n\nef gh}", "\\block{ab\n\n\\blankline\n\nef gh}"},
        {"\\block{ab\n\n\\strong{\\emph{[cd]}}\n\nef gh}", "\\block{ab\n\n\\blankline\n\nef gh}"},
        {"\\block{ab \\strong{[cd]}\n\nef gh}", "\\block{ab\n\nef gh}"},
        {"\\block{ab\n\n\\strong{ [cd]}\n\nef gh}", "\\block{ab\n\n\\blankline\n\nef gh}"},
        {"a\\strong{ [cd]}e", "a\\strong{ }e"},
        {"a\\strong{[bc]}\n\\newline()d", "a\n\\newline()d"},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            char marked[256], source[256], expected[256];
            snprintf(marked, sizeof(marked), WE_DOC("%s"), rows[row].source);
            const char *open = strchr(marked, '[');
            const char *close = strchr(marked, ']');
            CHECK(open && close && open < close);
            const size_t from = (size_t)(open - marked), to = (size_t)(close - marked) - 1;
            snprintf(source, sizeof(source), "%.*s%.*s%s", (int)from, marked,
                     (int)(close - open - 1), open + 1, close + 1);
            if (rows[row].expected)
            {
                snprintf(expected, sizeof(expected), WE_DOC("%s"), rows[row].expected);
            }
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2034,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            bool committed = false;
            CHECK(revealed_edit(session, from, to, "", 1, &committed));
            if (committed != (rows[row].expected != NULL) ||
                !bytes_are(session, committed ? expected : source))
            {
                size_t n = 0;
                const unsigned char *now = litryn_editor_session_bytes(session, &n);
                fprintf(stderr, "wrapper emptying: row %zu %s [%.*s]\n", row,
                        committed ? "committed" : "refused", (int)n, (const char *)now);
            }
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, committed ? expected : source));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef WE_DOC
    puts("PASS Delete and Backspace across a wrapper's edge reach its text, the caret inside it; "
         "deleting all of a wrapper's text deletes it, typing over it keeps it, for Strong, a "
         "colour, a named format, a prose script and a link, at a line end and in a block's body, "
         "as the session's default and as the worker runs it, equal to cold, one Undo step");
    return true;
}

/* One edit of a marked document as the session plans it: `[`…`]` the source bytes the Source
 * selection reveals, `@` the opening `open`. `key` deletes from the caret at `[` (`[]`): -1
 * Backspace, 1 Delete, as the hosts send it; else `text` replaces the selection (empty: Delete),
 * `enter` breaks it, or `format` sets Strong on it. The result's bytes in `out`, whether it
 * committed (a refusal keeps every byte); each commit equal to cold, one Undo step back to the
 * source and Redo exact. The markers' byte offsets are sent as the Source reveal counts them, in
 * UTF-16 units. */
static bool link_twin_edit(const char *marked_body, const char *open, int key, const char *text,
                           bool enter, bool format, int mode, char *out, size_t out_size,
                           bool *committed)
{
    char body[512], marked[640], source[640];
    size_t used = 0;
    for (const char *p = marked_body; *p; ++p)
    {
        const size_t piece = *p == '@' ? strlen(open) : 1;
        CHECK(used + piece < sizeof(body));
        memcpy(body + used, *p == '@' ? open : p, piece);
        used += piece;
    }
    body[used] = 0;
    CHECK(snprintf(marked, sizeof(marked), "\\paginate(text){\\heading(intro){Intro}\n\n%s}\n",
                   body) < (int)sizeof(marked));
    const char *from_mark = strchr(marked, '[');
    const char *to_mark = strchr(marked, ']');
    CHECK(from_mark && to_mark && from_mark < to_mark);
    const size_t from_byte = (size_t)(from_mark - marked);
    const size_t to_byte = (size_t)(to_mark - marked) - 1;
    snprintf(source, sizeof(source), "%.*s%.*s%s", (int)from_byte, marked,
             (int)(to_mark - from_mark - 1), from_mark + 1, to_mark + 1);
    /* UTF-16 units: one per scalar, two above U+FFFF (a lead byte of four). */
    size_t from = 0, to = 0;
    for (size_t i = 0; i < to_byte; ++i)
    {
        const unsigned char byte = (unsigned char)source[i];
        const size_t units = (byte & 0xc0u) == 0x80u ? 0 : byte >= 0xf0u ? 2 : 1;
        from += i < from_byte ? units : 0;
        to += units;
    }
    litryn_live_native_policy worker = worker_policy(false);
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    if (mode)
    {
        policy.native = &worker;
    }
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2035, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    const litryn_u64 revision = litryn_editor_session_state(session).revision;
    litryn_editor_receipt receipt;
    if (format)
    {
        litryn_editor_command c = {.sequence = 1,
                                   .revision = revision,
                                   .kind = LITRYN_EDITOR_SET_FORMAT,
                                   .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                   .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                                   .from = from,
                                   .to = to};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    }
    else
    {
        /* A key's caret: where the reveal of the byte after it starts, or of the byte before it
         * ends. */
        litryn_editor_command q = {.revision = revision, .from = from, .to = key ? from + 1 : to};
        litryn_result revealed = litryn_editor_session_reveal(session, &q, &receipt);
        bool before = false;
        if (key && (revealed != LITRYN_OK || receipt.status != LITRYN_OK) && from)
        {
            q.from = from - 1;
            q.to = from;
            revealed = litryn_editor_session_reveal(session, &q, &receipt);
            before = true;
        }
        if (revealed != LITRYN_OK || receipt.status != LITRYN_OK || !(key || receipt.has_selection))
        {
            fprintf(stderr, "link edit: no selection at [%zu, %zu) of %s\n", from, to, source);
        }
        CHECK(revealed == LITRYN_OK && receipt.status == LITRYN_OK &&
              (key || receipt.has_selection));
        if (key)
        {
            litryn_live_edit_target caret = receipt.reveal;
            if (before)
            {
                caret.anchor = caret.focus;
            }
            caret.focus = caret.anchor;
            CHECK(key_delete(session, caret, key > 0, 1, committed));
        }
        else
        {
            litryn_editor_command c = {.sequence = 1,
                                       .revision = revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = receipt.reveal,
                                       .action = enter ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                       : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = enter ? NULL : text,
                                       .length = enter ? 0 : strlen(text)};
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            *committed = receipt.status == LITRYN_OK && receipt.update.committed;
        }
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    CHECK(length < out_size);
    memcpy(out, bytes, length);
    out[length] = 0;
    if (*committed)
    {
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source));
        CHECK(undo_step(session, 3, true, &report) && bytes_are(session, out));
    }
    else
    {
        CHECK(bytes_are(session, source));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

/* `body` with `@` spelled `open`, in the document link_twin_edit makes. */
static bool link_twin_document(const char *body, const char *open, char *out, size_t out_size)
{
    char spelled[512];
    size_t used = 0;
    for (const char *p = body; *p; ++p)
    {
        const size_t piece = *p == '@' ? strlen(open) : 1;
        CHECK(used + piece < sizeof(spelled));
        memcpy(spelled + used, *p == '@' ? open : p, piece);
        used += piece;
    }
    spelled[used] = 0;
    CHECK(snprintf(out, out_size, "\\paginate(text){\\heading(intro){Intro}\n\n%s}\n", spelled) <
          (int)out_size);
    return true;
}

/* Delete before a letter whose combining mark opens a span deletes the whole grapheme
 * (EDITING "Unicode boundaries"): the mark inside the span goes too, and a span it leaves empty
 * goes by the wrapper rule (EDITING "Inside fixed formatting"); Backspace after such a span takes
 * the same grapheme from its other end, at a paragraph's start or end too. The grapheme is one
 * cluster that no stop's text holds. A span of another face composes (TYPESETTING: the grapheme is
 * set in its base's key). As the session's default and as the worker runs it, each commit equal to
 * cold, one Undo step, Redo exact. */
static bool grapheme_across_wrapper(void)
{
    static const struct
    {
        const char *body;
        int key;
        const char *expected;
    } rows[] = {
        {"x []a@\xcc\x81"
         "b}c",
         1, "x @b}c"},
        {"x []a@\xcc\x81}c", 1, "x c"},
        {"x a@\xcc\x81[]b}c", -1, "x @b}c"},
        {"x a@\xcc\x81}[]c", -1, "x c"},
        {"xy []a@\xcc\x81}", 1, "xy\\space"},
        {"a@\xcc\x81[]b} y", -1, "@b} y"},
        /* Backspace at the start of the paragraph after one ending in such a grapheme joins
         * them; the grapheme stays. */
        {"a@\xcc\x81}\n\n[]y", -1, "a@\xcc\x81}y"},
    };

    static const char *const opens[] = {"\\underline{", "\\emph{", "\\strong{",
                                        "\\color((r: 160, g: 40, b: 20)){"};
    for (size_t o = 0; o < sizeof(opens) / sizeof(*opens); ++o)
    {
        for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
        {
            char want[640];
            CHECK(link_twin_document(rows[i].expected, opens[o], want, sizeof(want)));
            for (int mode = 0; mode < 2; ++mode)
            {
                char out[640];
                bool committed = false;
                CHECK(link_twin_edit(rows[i].body, opens[o], rows[i].key, "", false, false, mode,
                                     out, sizeof(out), &committed));
                if (!committed || strcmp(out, want))
                {
                    fprintf(stderr, "grapheme across %s row %zu: %s\n  got  %s\n  want %s\n",
                            opens[o], i, committed ? "committed" : "refused", out, want);
                }
                CHECK(committed && !strcmp(out, want));
            }
        }
    }

    /* Beside a \\verb: a grapheme across the text and its payload goes whole, a payload left
     * empty with its command (EDITING "The general edit"); a key at its edge takes one scalar. */
    static const struct
    {
        const char *body;
        int key;
        const char *expected;
    } literal[] = {
        {"x a[]\\verb{y}z", 1, "x az"},
        {"x a\\verb{y}[]z", -1, "x az"},
        {"x []a\\verb{\xcc\x81}z", 1, "x z"},
        {"x a\\verb{\xcc\x81}[]z", -1, "x z"},
        {"x []a\\verb{\xcc\x81y}z", 1, "x \\verb{y}z"},
        {"x a[]\\verb{yw}z", 1, "x a\\verb{w}z"},
        {"x a\\verb{yw}[]z", -1, "x a\\verb{y}z"},
    };

    for (size_t i = 0; i < sizeof(literal) / sizeof(*literal); ++i)
    {
        char want[640];
        CHECK(link_twin_document(literal[i].expected, "", want, sizeof(want)));
        for (int mode = 0; mode < 2; ++mode)
        {
            case_line = (int)(300 + i);
            char out[640];
            bool committed = false;
            CHECK(link_twin_edit(literal[i].body, "", literal[i].key, "", false, false, mode, out,
                                 sizeof(out), &committed));
            if (!committed || strcmp(out, want))
            {
                fprintf(stderr, "beside a verb: row %zu %s\n", i, committed ? out : "refused");
            }
            CHECK(committed && !strcmp(out, want));
        }
    }

    /* A note's mark and a \\ref's label are each one object of the text: Delete before one or
     * Backspace after it removes the field whole (a note with its body). */
    static const struct
    {
        const char *body;
        int key;
    } fields[] = {
        {"x a[]\\footnote{n}z", 1},
        {"x a\\footnote{n}[]z", -1},
        {"x a[]\\ref(intro)z", 1},
        {"x a\\ref(intro)[]z", -1},
    };

    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); ++i)
    {
        for (int mode = 0; mode < 2; ++mode)
        {
            char out[640];
            bool committed = false;
            CHECK(link_twin_edit(fields[i].body, "", fields[i].key, "", false, false, mode, out,
                                 sizeof(out), &committed));
            if (!committed || strcmp(out, "\\paginate(text){\\heading(intro){Intro}\n\nx az}\n"))
            {
                fprintf(stderr, "field row %zu: %s %s\n", i, committed ? "committed" : "refused",
                        out);
            }
            CHECK(committed && !strcmp(out, "\\paginate(text){\\heading(intro){Intro}\n\nx az}\n"));
        }
    }

    /* A \\verb is one atom of its paragraph: text elsewhere in the paragraph edits as anywhere
     * (EDITING "Planners and admission"). */
    static const struct
    {
        const char *body;
        int key;
        const char *expected;
    } atoms[] = {
        {"x ab[] \\verb{y}z", -1, "x a \\verb{y}z"},
        {"x []ab \\verb{y}z", 1, "x b \\verb{y}z"},
        {"x \\verb{y} ab[]", -1, "x \\verb{y} a"},
    };

    for (size_t i = 0; i < sizeof(atoms) / sizeof(*atoms); ++i)
    {
        char want[160];
        snprintf(want, sizeof(want), "\\paginate(text){\\heading(intro){Intro}\n\n%s}\n",
                 atoms[i].expected);
        for (int mode = 0; mode < 2; ++mode)
        {
            char out[640];
            bool committed = false;
            CHECK(link_twin_edit(atoms[i].body, "", atoms[i].key, "", false, false, mode, out,
                                 sizeof(out), &committed));
            if (!committed || strcmp(out, want))
            {
                fprintf(stderr, "verb row %zu: %s %s\n", i, committed ? "committed" : "refused",
                        out);
            }
            CHECK(committed && !strcmp(out, want));
        }
    }
    puts("PASS Backspace and Delete take a grapheme whose mark opens a span whole, the span "
         "emptied going, at a paragraph's edge too, and one across a \\verb's payload, a payload "
         "emptied going with its command; a reference or a note mark beside goes whole, and "
         "elsewhere in a \\verb's paragraph they edit as anywhere; as the session's default and "
         "as the worker runs it");
    return true;
}

/* A grapheme across texts is one caret unit (EDITING "Unicode boundaries"), shaped as one cluster
 * (`a`: its base has a precomposed form with the mark) or two (`b`): no stop stands between its
 * texts; Right from the stop before its base moves past it, to its end stop in the span, and Left
 * back; a point on its base's part of the box lands before it, on its mark's part after it.
 * Display: "xy " 0-3, the base 3, the mark 4-6, then "z" or the paragraph's end. */
static bool grapheme_across_caret_unit(void)
{
    static const char *const bodies[] = {"xy a\\emph{\xcc\x81}z", "xy b\\emph{\xcc\x81}z",
                                         "xy a\\emph{\xcc\x81}", "xy b\\underline{\xcc\x81}"};
    for (size_t b = 0; b < sizeof(bodies) / sizeof(*bodies); ++b)
    {
        char source[128];
        snprintf(source, sizeof(source), "\\paginate(s){%s}\n", bodies[b]);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2050 + b,
                                                      &policy, source, strlen(source), NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        /* No stop inside the grapheme, either affinity. */
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK)
            {
                CHECK(stop.logical != 4 && stop.logical != 5);
            }
        }
        litryn_live_edit_target before, end;
        CHECK(stop_target(session, 3, false, &before) && stop_target(session, 6, true, &end));
        litryn_native_edit_hit h;
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, before.anchor,
                                      LITRYN_NATIVE_EDIT_RIGHT, 0, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 6);
        CHECK(litryn_native_edit_move(snap.interaction, geometry.identity, end.anchor,
                                      LITRYN_NATIVE_EDIT_LEFT, 0, &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 3);
        /* Its pieces: the base's cell (logical 3) and the mark's (4), joined. */
        litryn_native_edit_cell base = {0}, mark = {0};
        size_t found = 0;
        for (size_t i = 0; i < geometry.count; ++i)
        {
            litryn_native_edit_cell cell;
            CHECK(litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK);
            if (cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && cell.start == 3)
            {
                base = cell;
                ++found;
            }
            if (cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && cell.start == 4)
            {
                mark = cell;
                ++found;
            }
        }
        CHECK(found == 2 && base.joined_after && !base.joined_before && mark.joined_before &&
              !mark.joined_after && base.target != mark.target && base.right <= mark.left);
        /* Two clusters: the mark's has no advance, its ink over the base's box, so both points
         * are on the base's cell; one cluster: the box halved between the pieces. */
        const litryn_i64 y = base.top + (base.bottom - base.top) / 2;
        const litryn_i64 unit = mark.right - base.left;
        const litryn_native_edit_cell *late = mark.right > mark.left ? &mark : &base;
        CHECK(litryn_native_edit_frame_point(snap.interaction, geometry.identity, base.target,
                                             SIZE_MAX, base.page, base.left + unit / 8, y,
                                             &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 3);
        CHECK(litryn_native_edit_frame_point(snap.interaction, geometry.identity, late->target,
                                             SIZE_MAX, late->page, mark.right - unit / 8, y,
                                             &h) == LITRYN_OK &&
              h.outcome == LITRYN_NATIVE_EDIT_CARET && h.stop.logical == 6);
        /* Its regions and cells travel in the inspection packet, each piece with its own. */
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A grapheme of one text shaped as several clusters is one cell, and travels too. */
    static const char *const one_text[] = {"\\paginate(s){e\xcc\x81\xcc\x81x}\n",
                                           "\\paginate(s){\xd7\xa9\xd7\x81\xd6\xb8\xd7\x90}\n"};
    for (size_t b = 0; b < sizeof(one_text) / sizeof(*one_text); ++b)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2060 + b,
                                                      &policy, one_text[b], strlen(one_text[b]),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        CHECK(table_packet_round_trip(session));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS a grapheme across texts is one caret unit, shaped as one cluster or two: no stop "
         "between its texts, Right and Left step over it whole, a point on it lands at its edge; "
         "its pieces and a grapheme "
         "shaped as several clusters travel in the inspection packet");
    return true;
}

/* A \\link's text is edited as a wrapper's is (EDITING "Inside fixed
 * formatting"): a link to an address and one to an id give exactly the bytes \\strong gives for
 * each deletion and typed replacement in one paragraph, inside the link, from outside into it,
 * from it out, over all of it with its neighbours and around a wrapper inside it, and across
 * paragraphs at the root and in a \\block; deleting all of its text deletes the link with its
 * target (an id's declaration stays where it is). Backspace and Delete at a paragraph break between
 * two links, a selection from one into the other and what is typed over it keep them apart,
 * whatever their targets; Enter in a link's text splits it; Strong over part of it goes inside its
 * body, over its edge on each side of that. As the session's default and as the worker runs it,
 * each commit equal to cold, one Undo step, Redo exact. */
static bool link_text_editing(void)
{
    static const char *const links[] = {"\\link(\"https://example.org\"){", "\\link(intro){"};

    static const struct
    {
        const char *body;
        const char *twin; /* the opening whose bytes the link's are */
        int key;
        const char *text;
    } rows[] = {
        {"a @b[c]d} e", "\\strong{", 0, ""},
        {"a @[bcd]} e", "\\strong{", 0, ""},
        {"a @[bcd]}e", "\\strong{", 0, ""},
        {"a[b @c]d} e", "\\strong{", 0, ""},
        {"a @b[c} d]e", "\\strong{", 0, ""},
        {"a[b @cd} e]f", "\\strong{", 0, ""},
        {"a@[b\\emph{c}d]}e", "\\strong{", 0, ""},
        {"a@b\\emph{[c]}d}e", "\\strong{", 0, ""},
        {"ab@[cd]}", "\\strong{", 0, ""},
        {"a @bc[]d} e", "\\strong{", -1, ""},
        {"a @b[]cd} e", "\\strong{", 1, ""},
        {"a @b[]} e", "\\strong{", -1, ""},
        {"a @b[c]d} e", "\\strong{", 0, "x"},
        {"a @[bcd]} e", "\\strong{", 0, "x"},
        {"a[b @c]d} e", "\\strong{", 0, "x"},
        {"a @b[c} d]e", "\\strong{", 0, "x"},
        {"a[b @cd} e]f", "\\strong{", 0, "x"},
        /* Across a paragraph break. */
        {"ab @c[d} ef\n\ng]h", "\\strong{", 0, ""},
        {"x @a[b}\n\n\\emph{c]d} y", "\\strong{", 0, ""},
        {"x a[b\n\n@c]d} y", "\\strong{", 0, ""},
        {"x @a[b}\n\n\\emph{c]d} y", "\\strong{", 0, "x"},
        {"\\block{x @a[b}\n\n\\emph{c]d} y}", "\\strong{", 0, ""},
    };

    /* Over a paragraph break between links: apart, as wrappers of different kinds. */
    static const struct
    {
        const char *body;
        int key;
        const char *text;
        const char *expected;
    } joins[] = {
        {"x @ab}\n\n@[]cd} y", -1, "", "x @ab}@cd} y"},
        {"x @ab[]}\n\n@cd} y", 1, "", "x @ab}@cd} y"},
        {"x @ab}\n\n\\link(\"https://example.com\"){[]cd} y", -1, "",
         "x @ab}\\link(\"https://example.com\"){cd} y"},
        {"\\block{x @ab}\n\n@[]cd} y}", -1, "", "\\block{x @ab}@cd} y}"},
        {"\\block{x @ab[]}\n\n@cd} y}", 1, "", "\\block{x @ab}@cd} y}"},
        {"x @a[b}\n\n@c]d} y", 0, "", "x @a}@d} y"},
        {"\\block{x @a[b}\n\n@c]d} y}", 0, "x", "\\block{x @ax}@d} y}"},
    };

    /* Enter in a link's text splits it, each part keeping the target (EDITING "The general
     * edit"); Strong over its edge wraps the text on each side, inside the link's body for its
     * part, over part of it goes inside its body and over all of it round the link. */
    static const struct
    {
        const char *body;
        bool enter;
        const char *expected; /* NULL: refused */
    } own[] = {
        {"a @b[]c} d", true, "a @b}\n\n@c} d"},
        {"a @b[c]d} e", true, "a @b}\n\n@d} e"},
        {"a @b[c]d} e", false, "a @b\\strong{c}d} e"},
        {"a @[bcd]} e", false, "a \\strong{@bcd}} e"},
        {"a[b @c]d} e", false, "a\\strong{b }@\\strong{c}d} e"},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            char twin[640];
            bool twin_committed = false;
            CHECK(link_twin_edit(rows[row].body, rows[row].twin, rows[row].key, rows[row].text,
                                 false, false, mode, twin, sizeof(twin), &twin_committed));
            const size_t twin_length = strlen(rows[row].twin);
            for (size_t l = 0; l < sizeof(links) / sizeof(*links); ++l)
            {
                char link[640], expected[640];
                bool committed = false;
                CHECK(link_twin_edit(rows[row].body, links[l], rows[row].key, rows[row].text, false,
                                     false, mode, link, sizeof(link), &committed));
                /* The twin's result with the link's opening in place of each of the twin's. */
                size_t used = 0;
                for (const char *p = twin; *p;)
                {
                    const bool opening = !strncmp(p, rows[row].twin, twin_length);
                    const size_t piece = opening ? strlen(links[l]) : 1;
                    CHECK(used + piece < sizeof(expected));
                    memcpy(expected + used, opening ? links[l] : p, piece);
                    used += piece;
                    p += opening ? twin_length : 1;
                }
                expected[used] = 0;
                if (committed != twin_committed || (committed && strcmp(link, expected)))
                {
                    fprintf(stderr, "link text: row %zu %s: %s; %s %s\n", row, links[l],
                            committed ? link : "refused", rows[row].twin,
                            twin_committed ? twin : "refused");
                }
                CHECK(committed == twin_committed);
                CHECK(!committed || !strcmp(link, expected));
            }
        }
        for (size_t row = 0; row < sizeof(joins) / sizeof(*joins); ++row)
        {
            for (size_t l = 0; l < sizeof(links) / sizeof(*links); ++l)
            {
                case_line = (int)(100 + row);
                char link[640], expected[640];
                bool committed = false;
                CHECK(link_twin_edit(joins[row].body, links[l], joins[row].key, joins[row].text,
                                     false, false, mode, link, sizeof(link), &committed));
                CHECK(
                    link_twin_document(joins[row].expected, links[l], expected, sizeof(expected)));
                if (!committed || strcmp(link, expected))
                {
                    fprintf(stderr, "link text: join %zu %s: %s\n", row, links[l],
                            committed ? link : "refused");
                }
                CHECK(committed && !strcmp(link, expected));
            }
        }
        for (size_t row = 0; row < sizeof(own) / sizeof(*own); ++row)
        {
            for (size_t l = 0; l < sizeof(links) / sizeof(*links); ++l)
            {
                case_line = (int)(200 + row);
                char link[640], expected[640] = "";
                bool committed = false;
                CHECK(link_twin_edit(own[row].body, links[l], 0, "", own[row].enter,
                                     !own[row].enter, mode, link, sizeof(link), &committed));
                CHECK(!own[row].expected ||
                      link_twin_document(own[row].expected, links[l], expected, sizeof(expected)));
                if (committed != (own[row].expected != NULL) ||
                    (committed && strcmp(link, expected)))
                {
                    fprintf(stderr, "link text: own %zu %s: %s\n", row, links[l],
                            committed ? link : "refused");
                }
                CHECK(committed == (own[row].expected != NULL));
                CHECK(!committed || !strcmp(link, expected));
            }
        }
    }
    puts("PASS a link's text takes the deletions and typed replacements a \\strong's does, in one "
         "paragraph and across paragraphs at the root and in a \\block; deleting all of it deletes "
         "the link with its target; "
         "links at a paragraph break stay apart; Enter splits it and Strong goes inside it; "
         "as the session's default and as the worker runs it, equal to cold, Undo and Redo exact");
    return true;
}

/* A body written `[[…]]` ends its command as one in braces does (LANGUAGE "Tokens"): what is typed
 * right after it, or after a dot there, and what a deletion brings there is text, with no `()`
 * before it. A name nothing ended still gets its `()`. As the session's default and as the worker
 * runs it, equal to cold, Undo exact. */
static bool text_after_literal_bodies(void)
{
    static const struct
    {
        const char *before, *after; /* The text on each side of the caret. */
        int key;                    /* 0: `text` is typed, -1: Backspace, 1: Delete. */
        const char *text;
        const char *expected;
    } rows[] = {
        {"Run \\verb[[code here]]", " now", 0, "x", "Run \\verb[[code here]]x now"},
        {"Run \\verb[=[t[i]]=]", " now", 0, "7", "Run \\verb[=[t[i]]=]7 now"},
        {"Run \\verb[[code]]", " now", 0, "(", "Run \\verb[[code]]( now"},
        {"Run \\verb[[code]]", " now", 0, "[", "Run \\verb[[code]][ now"},
        {"Run \\verb[[code]]", " now", 0, "-", "Run \\verb[[code]]- now"},
        {"Run \\verb[[code]].", " now", 0, "x", "Run \\verb[[code]].x now"},
        {"Run \\verb[[code]] ", "now", -1, "", "Run \\verb[[code]]now"},
        {"Run \\verb[[code]]", " now", 1, "", "Run \\verb[[code]]now"},
        {"So \\strong[[loud]]", " now", 0, "x", "So \\strong[[loud]]x now"},
        {"So \\color(red)[[red]]", " now", 0, "x", "So \\color(red)[[red]]x now"},
        {"So \\format(font-size: 14pt)[[big]]", " now", 0, "x",
         "So \\format(font-size: 14pt)[[big]]x now"},
        {"\\block{Run \\verb[[code]]", " now}", 0, "x", "\\block{Run \\verb[[code]]x now}"},
        {"Page \\page-number", " now", 0, "x", "Page \\page-number()x now"},
        {"Page \\page-number.", " now", 0, "x", "Page \\page-number().x now"},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            static const char head[] = "\\paginate(text){";
            char source[256], expected[256];
            snprintf(source, sizeof(source), "%s%s%s}\n", head, rows[row].before, rows[row].after);
            snprintf(expected, sizeof(expected), "%s%s}\n", head, rows[row].expected);
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            policy.native = mode ? &worker : policy.native;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2032,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_edit_target at;
            CHECK(ready(session) &&
                  byte_stop(session, strlen(head) + strlen(rows[row].before), &at));
            litryn_editor_command c = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = at,
                                       .action = rows[row].key < 0
                                                     ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                 : rows[row].key ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                                 : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = rows[row].text,
                                       .length = strlen(rows[row].text)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            if (!bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "after a literal body: row %zu: %.*s", row, (int)length, bytes);
            }
            CHECK(bytes_are(session, expected));
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
            CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    puts("PASS text typed or brought right after a body written [[...]] stands there as text, and "
         "a bare name still ends with ()");
    return true;
}

/* A range in a \\block's body from text inside a wrapper in one paragraph to text in another
 * (EDITING "Joins"): deleted, or typed over, it gives the bytes the same range
 * gives across root paragraphs, each wrapper keeping its remaining text, apart, nested ones too, a
 * paragraph between deleted whole; a wrapper left no text goes, typed text keeps the wrapper it is
 * typed in; of the two spaces beside what is deleted the one that would end a wrapper's text goes
 * along (EDITING "The space beside a deletion"). As the session's default and as the worker runs
 * it, equal to cold, one Undo step, Redo exact. */
static bool block_wrapper_range_deletion(void)
{
    static const struct
    {
        const char *body;
        const char *text;
        const char *expected; /* The block's body; NULL: as the root's alone tells. */
    } rows[] = {
        {"x \\strong{a[b}\n\n\\emph{c]d} y", "", NULL},
        {"x \\strong{a[b}\n\n\\strong{c]d} y", "", NULL},
        {"x \\emph{a[b}\n\n\\strong{c]d} y", "", NULL},
        {"x \\strong{a[b}\n\nc]d y", "", NULL},
        {"x a[b\n\n\\strong{c]d} y", "", NULL},
        {"x \\strong{[ab}\n\n\\emph{c]d} y", "", NULL},
        {"x \\strong{a[b}\n\n\\emph{cd]} y", "", NULL},
        {"x \\strong{\\emph{a[b}}\n\n\\strike{c]d} y", "", NULL},
        {"x \\strong{a\\emph{[b}}\n\n\\strike{c]d} y", "", NULL},
        {"x \\strong{a[b}\n\nmid\n\n\\emph{c]d} y", "", NULL},
        {"x \\strong{a[b}\n\n\\emph{mid}\n\n\\emph{c]d} y", "", NULL},
        {"x \\strong{a [b}\n\n\\emph{c] d} y", "", "x \\strong{a}\\emph{ d} y"},
        {"x \\strong{a[b}\n\n\\emph{c]d} y", "Z", NULL},
        {"x \\strong{[ab}\n\n\\emph{c]d} y", "Z", NULL},
        {"x \\underline{a[b}\n\n\\emph{c]d} y", "", NULL},
        {"x \\strong{a[b}\n\n\\link(\"https://example.org\"){c]d} y", "", NULL},
        {"x \\format(font-size: 11pt){a[b}\n\n\\underline{c]d} y", "", NULL},
        {"x \\link(intro){a[b}\n\n\\link(intro){c]d} y", "", NULL},
        {"x \\link(intro){a[b}\n\n\\emph{c]d} y", "Z", NULL},
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            case_line = (int)row;
            char block[256], root[640], scoped[640], expected[640] = "";
            bool root_committed = false, committed = false;
            CHECK(snprintf(block, sizeof(block), "\\block{%s}", rows[row].body) <
                  (int)sizeof(block));
            CHECK(link_twin_edit(block, "", 0, rows[row].text, false, false, mode, scoped,
                                 sizeof(scoped), &committed));
            /* The root's bytes, inside the block's braces. */
            CHECK(link_twin_edit(rows[row].body, "", 0, rows[row].text, false, false, mode, root,
                                 sizeof(root), &root_committed));
            CHECK(root_committed);
            const size_t head = strlen("\\paginate(text){\\heading(intro){Intro}\n\n");
            const size_t tail = strlen("}\n");
            CHECK(strlen(root) > head + tail);
            CHECK(snprintf(expected, sizeof(expected), "%.*s\\block{%.*s}}\n", (int)head, root,
                           (int)(strlen(root) - head - tail), root + head) < (int)sizeof(expected));
            if (rows[row].expected)
            {
                char body[640], written[640];
                CHECK(snprintf(body, sizeof(body), "\\block{%s}", rows[row].expected) <
                      (int)sizeof(body));
                CHECK(link_twin_document(body, "", written, sizeof(written)));
                CHECK(!strcmp(expected, written));
            }
            if (!committed || strcmp(scoped, expected))
            {
                fprintf(stderr, "block wrapper range: row %zu: %s\n", row,
                        committed ? scoped : "refused");
            }
            CHECK(committed && !strcmp(scoped, expected));
        }
    }
    /* Enter over a range across root paragraphs from or into a span closes and reopens it with
     * its own header, as \\strong with its spelling, a link too (EDITING "The general edit"). */
    static const char *const enters[] = {"x @a[b}\n\nc]d y", "x a[b\n\n@c]d} y",
                                         "x @a[b}\n\n@c]d} y"};
    static const char *const spans[] = {"\\underline{", "\\format(font-size: 11pt){",
                                        "\\link(intro){"};
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t row = 0; row < sizeof(enters) / sizeof(*enters); ++row)
        {
            char twin[640];
            bool twin_committed = false;
            CHECK(link_twin_edit(enters[row], "\\strong{", 0, "", true, false, mode, twin,
                                 sizeof(twin), &twin_committed));
            CHECK(twin_committed);
            for (size_t w = 0; w < sizeof(spans) / sizeof(*spans); ++w)
            {
                case_line = (int)(100 + row * 3 + w);
                char span[640], expected[640];
                bool committed = false;
                CHECK(link_twin_edit(enters[row], spans[w], 0, "", true, false, mode, span,
                                     sizeof(span), &committed));
                size_t used = 0;
                for (const char *p = twin; *p;)
                {
                    const bool opening = !strncmp(p, "\\strong{", 8);
                    const size_t piece = opening ? strlen(spans[w]) : 1;
                    CHECK(used + piece < sizeof(expected));
                    memcpy(expected + used, opening ? spans[w] : p, piece);
                    used += piece;
                    p += opening ? 8 : 1;
                }
                expected[used] = 0;
                if (!committed || strcmp(span, expected))
                {
                    fprintf(stderr, "root enter: row %zu %s: %s\n", row, spans[w],
                            committed ? span : "refused");
                }
                CHECK(committed && !strcmp(span, expected));
            }
        }
    }
    /* An empty wrapper, span or link in a paragraph between goes with it (EDITING "The general
     * edit"). */
    for (int mode = 0; mode < 2; ++mode)
    {
        for (size_t w = 0; w < sizeof(spans) / sizeof(*spans); ++w)
        {
            char out[640];
            bool committed = true;
            CHECK(link_twin_edit("a[b\n\nx@}y\n\nc]d", spans[w], 0, "", false, false, mode, out,
                                 sizeof(out), &committed));
            CHECK(committed && !strcmp(out, "\\paginate(text){\\heading(intro){Intro}\n\nad}\n"));
        }
    }
    puts("PASS a range in a \\block's body from one wrapper's text into another paragraph's gives "
         "the root's bytes, each wrapper keeping its remaining text, typed text keeping its "
         "wrapper; Enter over a range across root paragraphs reopens a span or a link; as "
         "the session's default and as the worker runs it, equal to cold, Undo and Redo exact");
    return true;
}

/* Backspace, Delete, a selection's deletion and typing over a selection inside a span a named style
 * formats, `\format(name)` (whatever the style sets), as in plain text and in a span of direct
 * properties: each commits, equal to a cold compile, as the session's default and with plans,
 * sections and pages reused and verified; a letter typed there and Backspace at the caret it left
 * restore the exact bytes. Published "it in her own hand.": the span's text from logical 3, "her"
 * 6-8. */
static bool styled_span_deletion(void)
{
    static const struct
    {
        const char *head, *tail;
    } wrappers[] = {
        {"\\paginate(s){it ", ".}\n"},
        {"\\style(lean,font-size:11pt)\n\\paginate(s){it \\format(lean){", "}.}\n"},
        {"\\style(lean,color:(r:160,g:40,b:20))\n\\paginate(s){it \\format(lean){", "}.}\n"},
        {"\\style(lean,font-weight:700)\n\\paginate(s){it \\format(lean){", "}.}\n"},
        {"\\style(lean,italic:true)\n\\paginate(s){it \\format(lean){", "}.}\n"},
        {"\\style(lean,font-size:11pt)\n\\paginate(s){it \\format(lean,italic:true){", "}.}\n"},
        {"\\style(lean,font-size:11pt)\n\\paginate(s){it \\strong{\\format(lean){", "}}.}\n"},
        {"\\paginate(s){it \\format(font-size:11pt){", "}.}\n"},
        {"\\style(lean,font-size:11pt)\n\\style(body,font-size:10pt)\n\\document(style:body)\n"
         "\\paginate(s){it \\format(lean){",
         "}.}\n"},
    };

    static const struct
    {
        size_t at;
        bool after, forward;
        size_t to;        /* A selection's end, or 0: a key from the stop. */
        const char *text; /* Typed over the selection. */
        const char *expected;
        size_t caret;
    } keys[] = {
        {7, false, false, 0, "", "in er own hand", 6}, {6, false, true, 0, "", "in er own hand", 6},
        {9, true, false, 0, "", "in he own hand", 8},  {6, false, false, 10, "", "in own hand", 6},
        {6, false, false, 9, "Q", "in Q own hand", 7},
    };

    for (size_t w = 0; w < sizeof(wrappers) / sizeof(*wrappers); ++w)
    {
        char source[256];
        snprintf(source, sizeof(source), "%s%s%s", wrappers[w].head, "in her own hand",
                 wrappers[w].tail);
        for (int mode = 0; mode < 2; ++mode)
        {
            litryn_live_native_policy worker = worker_policy(true);
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            for (size_t k = 0; k <= sizeof(keys) / sizeof(*keys); ++k)
            {
                case_line = (int)(w * 100 + k * 10 + (size_t)mode);
                test_allocator_state memory = {0};
                litryn_editor_session *session;
                litryn_live_report report;
                CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2227,
                                                              &policy, source, strlen(source), NULL,
                                                              0, NULL, &session) == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                char expected[256];
                bool committed = false;
                litryn_live_edit_target at;
                size_t caret = 0;
                if (k == sizeof(keys) / sizeof(*keys))
                {
                    /* A letter typed before the e of her, then Backspace at its caret. */
                    CHECK(range_edit(session, 7, false, 7, false, "X", false, 1, &committed) &&
                          committed);
                    snprintf(expected, sizeof(expected), "%s%s%s", wrappers[w].head,
                             "in hXer own hand", wrappers[w].tail);
                    CHECK(bytes_are(session, expected));
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                    CHECK(settled_caret(session, &at));
                    CHECK(key_delete(session, at, false, 2, &committed));
                    snprintf(expected, sizeof(expected), "%s", source);
                    caret = 7;
                }
                else if (keys[k].to)
                {
                    CHECK(range_edit(session, keys[k].at, keys[k].after, keys[k].to, false,
                                     keys[k].text, false, 1, &committed));
                    snprintf(expected, sizeof(expected), "%s%s%s", wrappers[w].head,
                             keys[k].expected, wrappers[w].tail);
                    caret = keys[k].caret;
                }
                else
                {
                    CHECK(stop_target(session, keys[k].at, keys[k].after, &at));
                    CHECK(key_delete(session, at, keys[k].forward, 1, &committed));
                    snprintf(expected, sizeof(expected), "%s%s%s", wrappers[w].head,
                             keys[k].expected, wrappers[w].tail);
                    caret = keys[k].caret;
                }
                if (!committed)
                    fprintf(stderr, "styled span deletion: wrapper %zu key %zu mode %d refused\n",
                            w, k, mode);
                CHECK(committed && bytes_are(session, expected));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t now = 0;
                CHECK(caret_logical(session, &now));
                if (now != caret)
                    fprintf(stderr, "styled span deletion: wrapper %zu key %zu caret %zu\n", w, k,
                            now);
                CHECK(now == caret);
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }
    puts(
        "PASS Backspace, Delete, a selection's deletion and typing over it in a span a named style "
        "formats, and a typed letter taken back, as in plain text, equal to cold with and without "
        "reuse");
    return true;
}

/* Expands a span row's template: \1 its outer scopes' openings, \2 the span's header, \3 the
 * span's closing brace, \4 its outer scopes' closings, around "\\paginate(s){" ... "}\n". */
static bool span_bytes(char *out, size_t size, const char *head, const char *outer,
                       const char *open, const char *outer_close, const char *template)
{
    size_t n = (size_t)snprintf(out, size, "%s\\paginate(s){", head);
    for (const char *t = template; *t && n < size; ++t)
    {
        const char *part = *t == '\1'   ? outer
                           : *t == '\2' ? open
                           : *t == '\3' ? "}"
                           : *t == '\4' ? outer_close
                                        : NULL;
        n += part ? (size_t)snprintf(out + n, size - n, "%s", part)
                  : (size_t)snprintf(out + n, size - n, "%c", *t);
    }
    if (n < size)
    {
        n += (size_t)snprintf(out + n, size - n, "}\n");
    }
    CHECK(n < size);
    return true;
}

/* Enter in a span, `\format(...)` or its short form `\underline` or `\color(...)`, and a selection
 * crossing its edge (LANGUAGE §12: a span's body is inline text, a blank line in it an error):
 * Enter at a caret inside it closes it before the blank line and reopens it after with its own
 * header, with the fixed scopes inside and around it; at its edge it stays whole on its side;
 * Enter over a selection closes and reopens them likewise; Delete and typing over a selection
 * from before it into it, or from it to after it, keep the span on the retained text. Each
 * commits, composes and equals a cold compile as the session's default and with plans, sections
 * and pages reused and verified, the caret where the edit left it, one Undo step back to the
 * exact bytes. In a heading the span splits with the heading, its rest the next heading.
 * Published "it in her own hand.": the span's text from logical 3, "her" 6-8. */
static bool span_breaks(void)
{
    static const struct
    {
        const char *head, *outer, *open, *outer_close;
        bool crlf;
    } wrappers[] = {
        {"\\style(lean,font-size:11pt)\n", "", "\\format(lean){", "", false},
        {"\\style(lean,font-size:11pt)\n", "", "\\format(lean, italic: true){", "", false},
        {"", "", "\\format(font-size:11pt){", "", false},
        {"", "", "\\underline{", "", false},
        {"", "", "\\color((r:160,g:40,b:20)){", "", false},
        {"", "\\emph{", "\\format(font-size:11pt){", "}", false},
        {"\\style(lean,font-size:11pt)\n", "\\strong{", "\\format(lean){", "}", false},
        {"\\style(lean,font-size:11pt)\r\n", "", "\\format(lean){", "", true},
        {"", "", "\\strong{", "", false},
        {"", "", "\\emph{", "", false},
        {"", "", "\\strike{", "", false},
        {"", "", "^{", "", false},
        {"", "", "_{", "", false},
        {"", "\\strong{", "\\emph{", "}", false},
        {"\\style(lean,font-size:11pt)\r\n", "", "\\strong{", "", true},
    };

    /* \1 the outer scopes, \2 the span's header, \3 its brace, \4 the outer closings. */
    static const struct
    {
        size_t from, to;
        bool enter;
        const char *text, *expected;
        size_t caret;
        bool after; /* The caret on `from`'s after side, the previous cluster's: the span's end. */
    } keys[] = {
        {7, 7, true, NULL, "it \1\2in h\3\4\n\n\1\2er own hand\3\4.", 7, false},
        {9, 9, true, NULL, "it \1\2in her\3\4\n\n\1\2 own hand\3\4.", 9, false},
        {3, 3, true, NULL, "it \n\n\1\2in her own hand\3\4.", 2, false},
        {18, 18, true, NULL, "it \1\2in her own hand\3\4\n\n.", 18, false},
        {18, 18, true, NULL, "it \1\2in her own hand\3\4\n\n.", 18, true},
        {8, 13, true, NULL, "it \1\2in he\3\4\n\n\1\2\\space()hand\3\4.", 8, false},
        {1, 5, true, NULL, "i\n\n\1\2\\space()her own hand\3\4.", 1, false},
        {1, 5, false, "", "i\1\2 her own hand\3\4.", 1, false},
        {1, 5, false, "Q", "iQ\1\2 her own hand\3\4.", 2, false},
        {12, 19, false, "", "it \1\2in her ow\3\4", 12, false},
        {12, 19, false, "s", "it \1\2in her ows\3\4", 13, false},
    };

    for (size_t w = 0; w < sizeof(wrappers) / sizeof(*wrappers); ++w)
    {
        char source[256];
        CHECK(span_bytes(source, sizeof(source), wrappers[w].head, wrappers[w].outer,
                         wrappers[w].open, wrappers[w].outer_close, "it \1\2in her own hand\3\4."));
        for (int mode = 0; mode < 2; ++mode)
        {
            litryn_live_native_policy worker = worker_policy(true);
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
            {
                policy.native = &worker;
            }
            for (size_t k = 0; k < sizeof(keys) / sizeof(*keys); ++k)
            {
                case_line = (int)(w * 100 + k * 10 + (size_t)mode);
                test_allocator_state memory = {0};
                litryn_editor_session *session;
                litryn_live_report report;
                CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2229,
                                                              &policy, source, strlen(source), NULL,
                                                              0, NULL, &session) == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
                char expected[256];
                CHECK(span_bytes(expected, sizeof(expected), wrappers[w].head, wrappers[w].outer,
                                 wrappers[w].open, wrappers[w].outer_close, keys[k].expected));
                if (wrappers[w].crlf && keys[k].enter)
                {
                    /* The blank line in the source's own line ending. */
                    char *blank = strstr(expected, "\n\n");
                    CHECK(blank && strlen(expected) + 2 < sizeof(expected));
                    memmove(blank + 4, blank + 2, strlen(blank + 2) + 1);
                    memcpy(blank, "\r\n\r\n", 4);
                }
                bool committed = false;
                CHECK(range_edit(session, keys[k].from, keys[k].after, keys[k].to,
                                 keys[k].after || keys[k].to != keys[k].from,
                                 keys[k].text ? keys[k].text : "", keys[k].enter, 1, &committed));
                if (!committed || !bytes_are(session, expected))
                {
                    size_t length = 0;
                    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                    fprintf(stderr, "span breaks: wrapper %zu key %zu mode %d %s: %.*s\n", w, k,
                            mode, committed ? "wrote" : "refused", (int)length,
                            (const char *)bytes);
                }
                CHECK(committed && bytes_are(session, expected));
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                      equals_cold(session, &report) && composes_cold(session));
                size_t now = 0;
                CHECK(caret_logical(session, &now));
                if (now != keys[k].caret)
                {
                    fprintf(stderr, "span breaks: wrapper %zu key %zu caret %zu\n", w, k, now);
                }
                CHECK(now == keys[k].caret);
                CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source));
                litryn_editor_session_destroy(session);
                CHECK(!memory.live_count);
            }
        }
    }
    /* In a \\block's body the span splits and the block holds both paragraphs. */
    {
        static const char block[] =
            "\\style(lean,font-size:11pt)\n\\paginate(s){\\block{it \\format(lean){in her own "
            "hand}.}}\n";
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2229, &policy,
                                                      block, sizeof(block) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        bool committed = false;
        CHECK(range_edit(session, 7, false, 7, false, "", true, 1, &committed) && committed);
        CHECK(bytes_are(session, "\\style(lean,font-size:11pt)\n\\paginate(s){\\block{it "
                                 "\\format(lean){in h}\n\n\\format(lean){er own hand}.}}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, block));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* Enter in a \\strong beside a span in its paragraph: the paragraph plans through the
     * span's window, and the \\strong splits as anywhere else. */
    {
        static const char strong[] =
            "\\style(lean,font-size:11pt)\n\\paginate(s){it \\strong{in her} \\format(lean){own "
            "hand}.}\n";
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2229, &policy,
                                                      strong, sizeof(strong) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        bool committed = false;
        CHECK(range_edit(session, 7, false, 7, false, "", true, 1, &committed) && committed);
        CHECK(bytes_are(session, "\\style(lean,font-size:11pt)\n\\paginate(s){it \\strong{in "
                                 "h}\n\n\\strong{er} \\format(lean){own hand}.}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, strong));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* A selection from inside a span into the \\emph after it (EDITOR_GUIDE's caption):
     * the span closes where the deletion starts and the \\emph reopens where it ends. */
    {
        static const char caption[] =
            "\\style(caption,font-size:18pt,italic:true)\n\\paginate(s){\\block(composer:line){"
            "\\format(caption){A short} \\emph{caption} uses it.}}\n";
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2229, &policy,
                                                      caption, sizeof(caption) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        bool committed = false;
        CHECK(range_edit(session, 1, false, 11, false, "", false, 1, &committed) && committed);
        CHECK(bytes_are(session, "\\style(caption,font-size:18pt,italic:true)\n\\paginate(s){"
                                 "\\block(composer:line){\\format(caption){A}\\emph{tion} uses "
                                 "it.}}\n"));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, caption));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* In a heading's text the span closes with the heading, and the rest, the span reopened, is
     * the next heading (EDITING "Enter in a heading or a list item"). */
    for (size_t k = 0; k < 2; ++k)
    {
        static const char heading[] =
            "\\style(lean,font-size:11pt)\n\\paginate(s){\\heading{it \\format(lean){in her}}\n\n"
            "Body.}\n";
        static const char *const split[] = {
            "\\style(lean,font-size:11pt)\n\\paginate(s){\\heading{it \\format(lean){in h}}\n\n"
            "\\heading{\\format(lean){er}}\n\nBody.}\n",
            "\\style(lean,font-size:11pt)\n\\paginate(s){\\heading{it \\format(lean){in h}}\n\n"
            "\\heading{\\format(lean){r}}\n\nBody.}\n"};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2229, &policy,
                                                      heading, sizeof(heading) - 1, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        bool committed = false;
        CHECK(range_edit(session, 7, false, k ? 8 : 7, k != 0, "", true, 1, &committed) &&
              committed && bytes_are(session, split[k]));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, heading));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    puts("PASS Enter in a \\format, \\underline or \\color span splits it, its own header "
         "reopened; a selection crossing its edge keeps the span on the retained text; equal to "
         "cold with and without reuse, one Undo step");
    return true;
}

/* Format → Strong, Emphasis, Strike and Underline over text inside a `\format(…){…}` scope, by
 * direct properties or a named style, and beside one: the wrapper goes round the scope where the
 * text is all of it, else inside its body, and Strong off takes one back out (also in a `\block`'s
 * body and an item), through the visual selection and the Source selection alike, as the session's
 * default and as the worker runs it (plans, sections and pages reused and verified), each commit
 * equal to cold. Where the scope itself sets the mark (`font-weight: 700`, `italic: true`, a named
 * style's, a `strike` or `underline` property) the state is on and on writes nothing, while off
 * parts a scope that sets nothing else, and writes the property over another. Turning off a wrapper
 * round a scope parts the wrapper beside the whole scope, and writes the property over it inside
 * where the scope's own options would be written twice; never a broken source. Logical offsets:
 * "ab cd ef gh", "cd" 3-5 (an item's marker takes three more). */
static bool marks_in_format_scope(void)
{
#define NOOP "="
#define VF "\\font(\"Serif\", file: \"fonts/serif.ttf\")\n\\style(body, font-family: \"Serif\")\n"

    static const struct
    {
        const char *head, *body;
        litryn_authored_wrapper_kind kind;
        bool on;
        size_t from, to, shift;
        const char *expected; /* NOOP: the state on, nothing written. */
    } rows[] = {
        {"", "ab \\format(font-size: 11pt){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5,
         0, "ab \\format(font-size: 11pt){\\strong{cd} ef} gh"},
        {"", "ab \\format(font-size: 11pt){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRIKE, true, 6, 8,
         0, "ab \\format(font-size: 11pt){cd \\strike{ef}} gh"},
        {"", "ab \\format(font-size: 11pt){cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, true, 6,
         8, 0, "ab \\format(font-size: 11pt){cd \\underline{ef}} gh"},
        {"", "ab \\format(italic: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0,
         "ab \\format(italic: true){\\strong{cd} ef} gh"},
        {"\\style(big,font-size:14pt)\n", "ab \\format(big){cd ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 8, 0, "ab \\strong{\\format(big){cd ef}} gh"},
        {"", "ab \\format(font-size: 11pt){\\emph{cd} ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG, true,
         3, 5, 0, "ab \\format(font-size: 11pt){\\strong{\\emph{cd}} ef} gh"},
        {"", "\\block{ab \\format(font-size: 11pt){cd ef} gh}", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         true, 3, 5, 0, "\\block{ab \\format(font-size: 11pt){\\emph{cd} ef} gh}"},
        /* Beside a \format in the paragraph, a named one or one setting the mark. */
        {"\\style(big,font-size:14pt)\n", "ab cd \\format(big){ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0, "ab \\strong{cd} \\format(big){ef} gh"},
        {"\\style(big,font-size:14pt)\n", "ab \\format(big){cd ef} \\format(font-weight: 700){gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0,
         "ab \\format(big){\\strong{cd} ef} \\format(font-weight: 700){gh}"},
        /* Off: each kind in a \format, in a \block's body and in an item. */
        {"", "ab \\format(font-size: 11pt){\\strong{cd} ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 3, 5, 0, "ab \\format(font-size: 11pt){cd ef} gh"},
        {"", "ab \\format(font-size: 11pt){\\emph{cd} ef} gh", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         false, 3, 5, 0, "ab \\format(font-size: 11pt){cd ef} gh"},
        {"", "ab \\format(font-size: 11pt){\\strike{cd} ef} gh", LITRYN_AUTHORED_WRAPPER_STRIKE,
         false, 3, 5, 0, "ab \\format(font-size: 11pt){cd ef} gh"},
        {"", "ab \\format(font-size: 11pt){\\underline{cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_UNDERLINE, false, 3, 5, 0,
         "ab \\format(font-size: 11pt){cd ef} gh"},
        {"", "ab \\underline{cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, false, 3, 5, 0,
         "ab cd\\underline{ ef} gh"},
        {"", "\\block(font-size: 11pt){ab \\strong{cd} ef gh}", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 3, 5, 0, "\\block(font-size: 11pt){ab cd ef gh}"},
        {"", "\\list{\\item{ab \\strong{cd} ef gh}}", LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5,
         3, "\\list{\\item{ab cd ef gh}}"},
        /* The scope sets the mark: on is a no-op, off parts it. */
        {"", "ab \\format(font-weight: 700){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5,
         0, NOOP},
        {"", "\\format(font-weight: 700){ab cd ef gh}", LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5,
         0, NOOP},
        {"", "ab \\format(italic: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_EMPHASIS, true, 3, 5, 0,
         NOOP},
        {"", "ab \\format(font-weight: 700){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5,
         0, "ab cd\\format(font-weight: 700){ ef} gh"},
        {"", "ab \\format(italic: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_EMPHASIS, false, 3, 5,
         0, "ab cd\\format(italic: true){ ef} gh"},
        {"", "ab \\format(font-size: 11pt, font-weight: 700){cd ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0, NOOP},
        {"", "\\block(font-weight: 700){ab cd ef gh}", LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5,
         0, NOOP},
        /* Any weight from 700 up is bold, as the profile reads it (LANGUAGE §6); below, not:
         * Strong goes inside the scope. In a variable font, whose axis draws them. */
        {VF, "\\block(body){ab \\format(font-weight: 800){cd ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0, NOOP},
        {VF, "\\block(body){ab \\format(font-weight: 800){cd ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5, 0,
         "\\block(body){ab cd\\format(font-weight: 800){ ef} gh}"},
        {VF, "\\block(body, font-weight: 800){ab cd ef gh}", LITRYN_AUTHORED_WRAPPER_STRONG, true,
         3, 5, 0, NOOP},
        {VF, "\\block(body){ab \\format(font-weight: 300){cd ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0,
         "\\block(body){ab \\format(font-weight: 300){\\strong{cd} ef} gh}"},
        {VF, "\\block(body){ab \\strong{\\format(font-weight: 300){cd} ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0, "\\block(body){ab \\strong{cd ef} gh}"},

        /* Beside a named style setting the weight, in a \block(style)'s body. */
        {"\\style(heavy, font-weight: 700)\n\\style(body, font-size: 11pt)\n",
         "\\block(body){ab \\format(font-size: 11pt){cd} ef \\format(heavy){gh}}",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0,
         "\\block(body){ab \\strong{\\format(font-size: 11pt){cd}} ef \\format(heavy){gh}}"},
        /* EDITOR_GUIDE "Named story text styles": Bold on "short" in the caption's span. */
        {"\\style(caption,font-size:18pt,italic:true)\n",
         "\\block(composer:line){\\format(caption){ab cd} ef gh}", LITRYN_AUTHORED_WRAPPER_STRONG,
         true, 3, 5, 0, "\\block(composer:line){\\format(caption){ab \\strong{cd}} ef gh}"},
        /* ... and its Italic over "A short" a no-op, off written beside the style; Bold off over
         * "short" in a \strong around the span. */
        {"\\style(caption,font-size:18pt,italic:true)\n",
         "\\block(composer:line){\\format(caption){ab cd} ef gh}", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         true, 0, 5, 0, NOOP},
        {"\\style(caption,font-size:18pt,italic:true)\n",
         "\\block(composer:line){\\format(caption){ab cd} ef gh}", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         false, 0, 5, 0, "\\block(composer:line){\\format(caption, italic: false){ab cd} ef gh}"},
        {"\\style(caption,font-size:18pt,italic:true)\n",
         "\\block(composer:line){\\strong{\\format(caption){ab cd}} ef gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5, 0,
         "\\block(composer:line){\\strong{\\format(caption){ab \\format(font-weight: 400){cd}}} ef "
         "gh}"},
        /* A mark the profile does not read (a named style's, a `strike` property's): on all the
         * selected text, on is a no-op with the state on; off parts the scope or writes the
         * property over its style where it shows, and on leaves the text it shows on in a scope the
         * selection's edge would part. */
        {"", "ab \\format(strike: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRIKE, true, 3, 5, 0,
         NOOP},
        {"", "ab \\format(strike: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRIKE, false, 3, 5, 0,
         "ab cd\\format(strike: true){ ef} gh"},
        {"", "ab \\format(strike: true){cd \\strike{ef}} gh", LITRYN_AUTHORED_WRAPPER_STRIKE, false,
         6, 8, 0, "ab \\format(strike: true){cd }ef gh"},
        {"", "ab \\format(strike: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRIKE, true, 0, 5, 0,
         "\\strike{ab }\\format(strike: true){cd ef} gh"},
        {"", "ab \\format(underline: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, true, 3,
         5, 0, NOOP},
        {"", "ab \\format(underline: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, false, 3,
         5, 0, "ab cd\\format(underline: true){ ef} gh"},
        {"", "ab \\format(underline: true){cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, true, 0,
         5, 0, "\\underline{ab }\\format(underline: true){cd ef} gh"},
        /* Underline and Strike are two lines: one never stands for the other. */
        {"", "ab \\strike{cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, true, 3, 5, 0,
         "ab \\strike{\\underline{cd} ef} gh"},
        {"", "ab \\underline{cd ef} gh", LITRYN_AUTHORED_WRAPPER_STRIKE, true, 3, 5, 0,
         "ab \\underline{\\strike{cd} ef} gh"},
        {"", "ab \\underline{cd ef} gh", LITRYN_AUTHORED_WRAPPER_UNDERLINE, true, 3, 5, 0, NOOP},
        {"\\style(heavy,font-weight:700)\n", "ab \\format(heavy){cd ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0, NOOP},
        {"\\style(heavy,font-weight:700)\n", "ab \\format(heavy){cd ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5, 0,
         "ab \\format(heavy){\\format(font-weight: 400){cd} ef} gh"},
        {"\\style(heavy,font-weight:700)\n", "ab \\format(heavy){cd \\strong{ef}} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 6, 8, 0,
         "ab \\format(heavy){cd \\format(font-weight: 400){ef}} gh"},
        {"\\style(heavy,font-weight:700)\n", "ab \\format(heavy){cd ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 0, 5, 0, "\\strong{ab }\\format(heavy){cd ef} gh"},
        /* A \\strong{ written beside one is one with it; the cleared mark's
         * \\format(font-weight: 400){ never is. */
        {"\\style(heavy,font-weight:700)\n", "\\strong{ab }cd \\format(heavy){ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 8, 0, "\\strong{ab cd \\format(heavy){ef}} gh"},
        {"\\style(heavy,font-weight:700)\n", "\\block(heavy){ab \\strong{cd} ef gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 0, 3, 0,
         "\\block(heavy){\\format(font-weight: 400){ab }\\strong{cd} ef gh}"},
        {"\\style(lean,italic:true)\n", "\\block(lean){ab cd ef gh}",
         LITRYN_AUTHORED_WRAPPER_EMPHASIS, true, 3, 5, 0, NOOP},
        /* A named style taking the weight away inside a \strong: not bold, so on is no no-op and
         * goes inside it. */
        {"\\style(light,font-weight:400)\n", "ab \\strong{\\format(light){cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0,
         "ab \\strong{\\format(light){\\strong{cd}} ef} gh"},
        /* A named style's 800 is bold too: a \strong inside it would make it lighter. */
        {VF "\\style(heavy,font-weight:800)\n", "\\block(body){ab \\format(heavy){cd ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, true, 3, 5, 0, NOOP},
        /* Strong off over a span inside the \strong: the \strong is parted beside a whole one,
         * whatever its header holds, and the weight written over it in part of one, whose header
         * stays one. */
        {"", "ab \\strong{\\format(font-size: 11pt){cd} ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 3, 5, 0, "ab \\format(font-size: 11pt){cd}\\strong{ ef} gh"},
        {"", "ab \\strong{\\format(font-size: 11pt){cd ef}} gh", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 3, 5, 0,
         "ab \\strong{\\format(font-size: 11pt){\\format(font-weight: 400){cd} ef}} gh"},
        {"", "\\strong{ab \\format(font-size: 11pt){cd ef gh}}", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 6, 8, 0,
         "\\strong{ab \\format(font-size: 11pt){cd \\format(font-weight: 400){ef} gh}}"},
        {"",
         "ab \\strong{\\format(font-size:"
         "                                                                                         "
         "                                                                                         "
         "                                                                                         "
         "                       "
         "11pt){cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5, 0,
         "ab \\format(font-size:"
         "                                                                                         "
         "                                                                                         "
         "                                                                                         "
         "                       "
         "11pt){cd}\\strong{ ef} gh"},
        /* Two spans, one with a long header, round the weight written over it. */
        {"",
         "\\strong{\\format(font-size:"
         "                                                                                         "
         "                                                                                         "
         "                                                                                         "
         "                       "
         "11pt){ab \\underline{cd ef gh}}}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 6, 8, 0,
         "\\strong{\\format(font-size:                                                             "
         "                                                                                         "
         "                                                                                         "
         "                                                   11pt){ab \\underline{cd "
         "\\format(font-weight: 400){ef} gh}}}"},
        {"", "ab \\strong{\\format(font-size: 11pt -- [x]\n){cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 5, 0,
         "ab \\format(font-size: 11pt -- [x]\n){cd}\\strong{ ef} gh"},
        {"", "ab \\format(font-weight: 700 -- [x]\n){cd} ef gh", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 3, 5, 0, "ab \\format(font-weight: 400 -- [x]\n){cd} ef gh"},
        /* Strong or Emphasis off over a range crossing a scope's edge inside the wrapper: the
         * wrapper is parted at the range's edges, and the scope with it where one cuts it, its own
         * header opened again. A \\link the range ends at the end of stays one. */
        {"\\style(big,font-size:14pt)\n", "ab \\strong{cd \\format(big){ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 8, 0, "ab cd \\format(big){ef}\\strong{ gh}"},
        {"", "\\strong{ab \\format(font-size: 11pt){cd} ef} gh", LITRYN_AUTHORED_WRAPPER_STRONG,
         false, 0, 5, 0, "ab \\format(font-size: 11pt){cd}\\strong{ ef} gh"},
        {"\\style(big,font-size:14pt)\n", "ab \\strong{cd} \\format(big){\\strong{ef}} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 8, 0, "ab cd \\format(big){ef} gh"},
        {"", "\\strong{ab \\link(\"https://example.org\"){cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 0, 5, 0,
         "ab \\link(\"https://example.org\"){cd}\\strong{ ef} gh"},
        {"\\style(big,font-size:14pt)\n", "\\strong{\\format(big){ab cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 8, 0,
         "\\strong{\\format(big){ab }}\\format(big){cd} ef gh"},
        {"\\style(big,font-size:14pt)\n", "\\emph{ab \\format(big){cd \\strong{ef}} gh}",
         LITRYN_AUTHORED_WRAPPER_EMPHASIS, false, 0, 5, 0,
         "ab \\format(big){cd}\\emph{\\format(big){ \\strong{ef}} gh}"},
        {"\\style(big,font-size:14pt)\n",
         "\\strong{\\format(big){ab cd} \\format(font-size: 11pt){ef gh}}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 8, 0,
         "\\strong{\\format(big){ab }}\\format(big){cd} \\format(font-size: 11pt){ef}"
         "\\strong{\\format(font-size: 11pt){ gh}}"},
        /* A \\link the range starts or ends inside is never split: its part of the range is
         * written over with the property cleared, the wrapper split at the link's edge. */
        {"", "\\strong{\\link(\"https://example.org\"){ab cd} ef} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 3, 8, 0,
         "\\strong{\\link(\"https://example.org\"){ab \\format(font-weight: 400){cd}}} ef gh"},
        {"", "\\strong{ab \\link(\"https://example.org\"){cd ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 6, 11, 0,
         "\\strong{ab \\link(\"https://example.org\"){cd \\format(font-weight: 400){ef}}} gh"},
        {"", "\\strong{ab \\link(\"https://example.org\"){cd ef} gh}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 0, 5, 0,
         "ab \\strong{\\link(\"https://example.org\"){\\format(font-weight: 400){cd} ef} gh}"},
        {"", "\\strong{ab \\link(\"https://example.org\"){cd ef gh}}",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 6, 8, 0,
         "\\strong{ab \\link(\"https://example.org\"){cd \\format(font-weight: 400){ef} gh}}"},
        {"", "\\strong{ab \\link(\"https://example.org\"){cd ef}} gh",
         LITRYN_AUTHORED_WRAPPER_STRONG, false, 6, 11, 0,
         "\\strong{ab \\link(\"https://example.org\"){cd \\format(font-weight: 400){ef}}} gh"},
        {"", "\\emph{ab \\link(\"https://example.org\"){cd \\emph{ef}} gh}",
         LITRYN_AUTHORED_WRAPPER_EMPHASIS, false, 6, 11, 0,
         "\\emph{ab \\link(\"https://example.org\"){cd \\emph{ef}}} gh"},
    };

    litryn_vector font;
    CHECK(
        read_fixture(LITRYN_TEST_ROOT "/examples/resources/SourceSerifVariable-Roman.ttf", &font));
    litryn_live_native_policy worker = session_native;
    worker.reuse_plans = worker.update_sections = worker.glyph_runs = true;
    worker.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    worker.retention_allocator = litryn_allocator_system();
    worker.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE;
    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        for (size_t run = 0; run < 4; ++run)
        {
            case_line = (int)(row * 4 + run);
            char source[2048], expected[2048];
            CHECK(snprintf(source, sizeof(source), "%s\\paginate(s){%s}\n", rows[row].head,
                           rows[row].body) < (int)sizeof(source));
            const bool changes = strcmp(rows[row].expected, NOOP) != 0;
            CHECK(snprintf(expected, sizeof(expected), "%s\\paginate(s){%s}\n", rows[row].head,
                           changes ? rows[row].expected : rows[row].body) < (int)sizeof(expected));
            const bool variable = strstr(rows[row].head, "fonts/serif.ttf") != NULL;
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (run & 1)
            {
                policy.native = &worker;
            }
            test_allocator_state memory = {0};
            litryn_editor_session *session;
            litryn_live_report report;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2231,
                                                          &policy, source, strlen(source), NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            CHECK(!variable ||
                  litryn_editor_session_library_supply(session, "fonts/serif.ttf", font.data,
                                                       font.length) == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
            litryn_editor_command c = {.sequence = 1,
                                       .revision = litryn_editor_session_state(session).revision,
                                       .kind = LITRYN_EDITOR_SET_FORMAT,
                                       .wrapper = rows[row].kind,
                                       .wrapper_state = rows[row].on
                                                            ? LITRYN_AUTHORED_EDIT_WRAPPER_ON
                                                            : LITRYN_AUTHORED_EDIT_WRAPPER_OFF};
            if (run < 2)
            {
                litryn_live_edit_target a, b;
                CHECK(stop_target(session, rows[row].from + rows[row].shift, false, &a) &&
                      stop_target(session, rows[row].to + rows[row].shift, true, &b));
                a.focus = b.anchor;
                c.target = a;
                c.format_visual = true;
            }
            else
            {
                /* The Source selection: from its first word's bytes to its last word's, once in
                 * each source, across a scope's delimiters between (ASCII, so UTF-16 units). */
                static const char text[] = "ab cd ef gh";
                char words[2][3] = {{text[rows[row].from], text[rows[row].from + 1], 0},
                                    {text[rows[row].to - 2], text[rows[row].to - 1], 0}};
                const char *at = strstr(source + strlen(rows[row].head), words[0]);
                const char *until = at ? strstr(at, words[1]) : NULL;
                CHECK(at != NULL && until != NULL);
                c.from = (size_t)(at - source);
                c.to = (size_t)(until - source) + 2;
            }
            /* The state the toolbar shows: on where the scope sets the mark. */
            litryn_editor_command query = c;
            query.sequence = 0;
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_format_query(session, &query, &receipt) == LITRYN_OK);
            CHECK(strcmp(rows[row].expected, NOOP) ||
                  receipt.format.state == LITRYN_LIVE_FORMAT_ON);
            CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
            if ((receipt.status == LITRYN_OK && receipt.update.committed) != changes ||
                !bytes_are(session, expected))
            {
                size_t length = 0;
                const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
                fprintf(stderr, "marks in format scope: row %zu run %zu reason %d: %.*s\n", row,
                        run, (int)receipt.format.reason, (int)length, (const char *)bytes);
            }
            CHECK((receipt.status == LITRYN_OK && receipt.update.committed) == changes);
            CHECK(bytes_are(session, expected));
            if (changes)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
                      (variable ? variable_equals_cold(session, &report, &font)
                                : equals_cold(session, &report)));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    litryn_vector_destroy(&font);
#undef VF
#undef NOOP
    case_line = 0;
    puts("PASS Strong, Emphasis and Strike over text in or beside a \\format scope go round it or "
         "inside its body and off takes them out, through the visual and the Source selection, "
         "equal "
         "to cold with and without reuse; a scope setting the mark shows it on, on a no-op, off "
         "parting it; never a broken source");
    return true;
}

static bool flow_typing_and_seams(void)
{
#define FS "\\paginate(text){"

    static const struct
    {
        const char *source;
        int key; /* 0 a range (`text` typed over it, "" deleting it), 1 Backspace, 2 Delete,
                  * 3 Enter, 4 `text` typed, at the stop `from`. */
        size_t from;
        bool from_after;
        size_t to;
        bool to_after;
        const char *text;
        const char *expected; /* NULL: refused. */
        size_t caret;
    } rows[] = {
        /* Typing across a \\block's blank line, CRLF too; a space typed across it. */
        {FS "\\block{ab cd\n\nef gh}}\n", 0, 3, false, 7, true, "X", FS "\\block{ab X gh}}\n", 4},
        {FS "\\block{ab\r\n\r\ncd}}\r\n", 0, 1, false, 3, true, "X", FS "\\block{aXd}}\r\n", 2},
        {FS "\\block{ab\n\ncd}}\n", 0, 1, false, 3, true, " ", FS "\\block{a d}}\n", 2},
        /* Over two paragraphs' wrappers of one kind, as Enter splits one: one, holding the typed
         * text. */
        {FS "x\\strong{ab}\n\n\\strong{cd}y}\n", 0, 1, false, 5, true, "Z", FS "x\\strong{Z}y}\n",
         2},
        /* A non-ASCII scalar after the seam: Backspace and Delete join, typing over keeps it. */
        {FS "x\\strong{ab}\n\n\\strong{\xc3\xa5"
            "d}y}\n",
         1, 3, false, 0, false, NULL,
         FS "x\\strong{ab\xc3\xa5"
            "d}y}\n",
         3},
        {FS "\\block{ab\n\n\xc3\xa5"
            "d}}\n",
         2, 2, true, 0, false, NULL,
         FS "\\block{ab\xc3\xa5"
            "d}}\n",
         2},
        {FS "\\block{ab\n\n\xc3\xa5"
            "d}}\n",
         0, 1, false, 2, false, "X",
         FS "\\block{aX\xc3\xa5"
            "d}}\n",
         2},
        /* A combining mark brought against the text before it joins as written, one grapheme
         * with it, as Word joins it; the caret after that grapheme. */
        {FS "x\\strong{ab}\n\n\\strong{\xcc\x81"
            "d}y}\n",
         1, 3, false, 0, false, NULL,
         FS "x\\strong{ab\xcc\x81"
            "d}y}\n",
         5},
        {FS "\\block{ab\n\n\xcc\x81"
            "d}}\n",
         2, 2, true, 0, false, NULL,
         FS "\\block{ab\xcc\x81"
            "d}}\n",
         4},
        {FS "\\block{ab\n\n\xcc\x81"
            "d}}\n",
         0, 1, false, 2, false, "",
         FS "\\block{a\xcc\x81"
            "d}}\n",
         3},
        {FS "\\block{ab\n\n\xcc\x81"
            "d}}\n",
         0, 1, false, 2, false, "X",
         FS "\\block{aX\xcc\x81"
            "d}}\n",
         4},
        {FS "ab\n\n\xcc\x81"
            "d}\n",
         1, 2, false, 0, false, NULL,
         FS "ab\xcc\x81"
            "d}\n",
         4},
        /* A paragraph's whole wrapper: a `\blankline` there takes the caret. */
        {FS "Ab\n\n\\strong{cd}\n\n\\strong{v}}\n", 0, 4, false, 5, true, "",
         FS "Ab\n\n\\strong{cd}\n\n\\blankline}\n", 4},

    /* That blank line, and one between paragraphs of a \\block: typed into, Enter after it,
     * Backspace and Delete removing it, as in root text. */
#define FB(scope, tail) FS "Ab\n\n\\" scope "{cd\n\n\\blankline()" tail "}}\n"
        {FB("block", ""), 1, 4, false, 0, false, NULL, FS "Ab\n\n\\block{cd}}\n", 4},
        {FB("block", "\n\nef"), 4, 4, false, 0, false, "Z", FS "Ab\n\n\\block{cd\n\nZ\n\nef}}\n",
         5},
        {FB("block", "\n\nef"), 1, 4, false, 0, false, NULL, FS "Ab\n\n\\block{cd\n\nef}}\n", 4},
        {FB("block", "\n\nef"), 2, 4, false, 0, false, NULL, FS "Ab\n\n\\block{cd\n\nef}}\n", 4},
        {FB("block", "\n\nef"), 3, 4, false, 0, false, NULL, FB("block", "\n\n\\blankline\n\nef"),
         4},
#undef FB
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
                      test_allocator_make(&memory), 2033, &policy, rows[row].source,
                      strlen(rows[row].source), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            bool committed = false;
            if (rows[row].key >= 3)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, rows[row].from, rows[row].from_after, &at));
                const bool enter = rows[row].key == 3;
                litryn_editor_command c = {.sequence = 1,
                                           .revision =
                                               litryn_editor_session_state(session).revision,
                                           .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                           .target = at,
                                           .action = enter ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                           : LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                           .text = enter ? NULL : rows[row].text,
                                           .length = enter ? 0 : strlen(rows[row].text)};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                committed = receipt.status == LITRYN_OK && receipt.update.committed;
            }
            else if (rows[row].key)
            {
                litryn_live_edit_target at;
                CHECK(stop_target(session, rows[row].from, rows[row].from_after, &at));
                CHECK(key_delete(session, at, rows[row].key == 2, 1, &committed));
            }
            else
            {
                CHECK(range_edit(session, rows[row].from, rows[row].from_after, rows[row].to,
                                 rows[row].to_after, rows[row].text, false, 1, &committed));
            }
            if (committed != (rows[row].expected != NULL))
                fprintf(stderr, "flow typing and seams: row %zu %s\n", row,
                        committed ? "committed" : "refused");
            CHECK(committed == (rows[row].expected != NULL));
            CHECK(bytes_are(session, rows[row].expected ? rows[row].expected : rows[row].source));
            if (committed)
            {
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                size_t caret = 0;
                CHECK(caret_logical(session, &caret));
                if (caret != rows[row].caret)
                    fprintf(stderr, "flow typing and seams: row %zu caret %zu\n", row, caret);
                CHECK(caret == rows[row].caret);
                /* The blank line left in the \format is typed into where the caret was left. */
                if (!rows[row].key && strstr(rows[row].expected, "\\blankline()"))
                {
                    litryn_live_edit_target blank;
                    CHECK(settled_caret(session, &blank));
                    litryn_editor_command c = {.sequence = 2,
                                               .revision =
                                                   litryn_editor_session_state(session).revision,
                                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                               .target = blank,
                                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                               .text = "Z",
                                               .length = 1};
                    litryn_editor_receipt receipt;
                    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                          receipt.status == LITRYN_OK && receipt.update.committed);
                    char typed[128];
                    const char *blank_at = strstr(rows[row].expected, "\\blankline()");
                    CHECK(snprintf(typed, sizeof(typed), "%.*sZ%s",
                                   (int)(blank_at - rows[row].expected), rows[row].expected,
                                   blank_at + strlen("\\blankline()")) < (int)sizeof(typed));
                    CHECK(bytes_are(session, typed));
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
                    CHECK(undo_step(session, 3, false, &report) &&
                          bytes_are(session, rows[row].expected));
                }
                CHECK(undo_step(session, 4, false, &report) &&
                      bytes_are(session, rows[row].source));
                CHECK(undo_step(session, 5, true, &report) &&
                      bytes_are(session, rows[row].expected));
                CHECK(undo_step(session, 6, false, &report) &&
                      bytes_are(session, rows[row].source));
            }
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
#undef FS
    puts("PASS typing over a selection across a block's or a wrapper's blank line makes one "
         "paragraph of the typed text, and a seam inside a grapheme is refused, as the session's "
         "default and as the worker runs it, equal to cold");
    return true;
}

/* The stop on the `after` side of logical position `at`, if any. */
static bool stop_on(litryn_editor_session *session, size_t at, bool after,
                    litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
        return false;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.logical == at && stop.after == after)
        {
            *out = (litryn_live_edit_target){snap.epoch,
                                             snap.generation,
                                             snap.revision,
                                             snap.attempt,
                                             snap.publication,
                                             geometry.identity.evaluation,
                                             geometry.identity.resources,
                                             stop.target,
                                             i,
                                             i};
            return true;
        }
    }
    return false;
}

static bool stop_after(litryn_editor_session *session, size_t at, litryn_live_edit_target *out)
{
    return stop_on(session, at, true, out);
}

/* The logical place of the caret the last publication leaves; false when it leaves none. */
static bool caret_left(litryn_editor_session *session, size_t *out)
{
    litryn_live_edit_target caret;
    if (!relocated_caret(session, &caret))
        return false;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret.anchor, &stop) ==
              LITRYN_OK);
    *out = stop.logical;
    return true;
}

/* One Undo or Redo step, composed, and the logical place of the caret its publication leaves. */
static bool history_caret(litryn_editor_session *session, size_t sequence, bool redo, size_t *caret)
{
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = redo ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    litryn_live_report report;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.has_selection);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
    return caret_left(session, caret);
}

/* Undo returns the page's caret to where the deletion or the letter undone was made, and Redo to
 * where that edit left it (EDITING "Undo and Redo"). At every stop of text beside the text atoms
 * (`\space(em)`,
 * `\tab`, `\nobreak{…}`, `\newline`), in a `\block` of a named style, and of a justified paragraph
 * with protrusion, glyph scaling, word spacing, a non-breaking space, a footnote and a quote: as
 * the session's default and as the worker runs it, equal to cold. Undo and Redo of a setting
 * changed in Source, whose text has no stop, move no caret: the page keeps its selection. */
static bool history_leaves_the_caret(void)
{
    static const char *const documents[] = {
        "\\style(scene-break, align: center)\n\\paginate(text){Before.\n\n"
        "\\block(scene-break){*\\space(em)*\\space(em)*}\n\nAfter.}\n",
        "\\paginate(text){A *\\tab*\\nobreak{*}\\newline* b.}\n",
        "\\document(align: justify, first-indent: 18pt, word-spacing: (min: 67%, max: 150%),\n"
        "  glyph-scaling: (min: 98%, max: 102%), protrusion: true)\n"
        "\\paginate(story){Said Mrs.\\nobreak{ }Halvorsen, who kept the key for thirty-one years "
        "and the catalogue for nearly as long.\\footnote{The ledger spells it three ways.}\n\n"
        "\\quote{They prove nothing at all, but they prove it very carefully.}}\n",
    };
    static const char *const settings[] = {"center", NULL, "justify"};
    size_t checked = 0;
    for (size_t d = 0; d < sizeof(documents) / sizeof(*documents); ++d)
    {
        for (int mode = 0; mode < 2; ++mode)
        {
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
                policy.native = &worker;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 2031, &policy, documents[d],
                      strlen(documents[d]), NULL, 0, NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            size_t sequence = 1;
            for (size_t at = 1; at < 200; ++at)
            {
                litryn_live_edit_target t;
                if (!stop_after(session, at, &t))
                    continue;
                case_line = (int)(d * 1000 + at);
                /* Backspace before the stop, then a letter typed at it. */
                for (int typing = 0; typing < 2; ++typing)
                {
                    bool committed = false;
                    if (typing)
                    {
                        CHECK(stop_after(session, at, &t));
                        litryn_editor_command c = {
                            .sequence = sequence++,
                            .revision = litryn_editor_session_state(session).revision,
                            .kind = LITRYN_EDITOR_VISUAL_EDIT,
                            .target = t,
                            .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                            .text = "Z",
                            .length = 1};
                        litryn_editor_receipt receipt;
                        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
                        committed = receipt.status == LITRYN_OK && receipt.update.committed;
                    }
                    else
                        CHECK(key_delete(session, t, false, sequence++, &committed));
                    CHECK(committed);
                    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.phase == LITRYN_LIVE_READY);
                    size_t edited = 0, undone = 0, redone = 0;
                    CHECK(caret_left(session, &edited));
                    const bool placed = history_caret(session, sequence++, false, &undone) &&
                                        history_caret(session, sequence++, true, &redone);
                    if (!placed || undone != at || redone != edited)
                        fprintf(stderr,
                                "history caret: document %zu mode %d %s at %zu: edit %zu, undo "
                                "%zu, redo %zu\n",
                                d, mode, typing ? "typed" : "deleted", at, edited, undone, redone);
                    CHECK(placed && undone == at && redone == edited);
                    size_t back = 0;
                    CHECK(history_caret(session, sequence++, false, &back) && back == at);
                    ++checked;
                }
            }
            /* A setting changed in Source: the restored text has no stop, so no caret moves. */
            if (settings[d])
            {
                size_t length = 0;
                const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
                const size_t from = (size_t)(strstr(bytes, settings[d]) - bytes);
                const litryn_editor_source_change change = {from, from + strlen(settings[d]),
                                                            "start", 5};
                const litryn_editor_command c = {.sequence = sequence++,
                                                 .revision =
                                                     litryn_editor_session_state(session).revision,
                                                 .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                 .changes = &change,
                                                 .count = 1};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY);
                size_t undone = SIZE_MAX, redone = SIZE_MAX, back = SIZE_MAX;
                CHECK(!history_caret(session, sequence++, false, &undone));
                CHECK(!history_caret(session, sequence++, true, &redone));
                CHECK(!history_caret(session, sequence++, false, &back));
            }
            CHECK(bytes_are(session, documents[d]));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    printf(
        "PASS Undo returns the page's caret to where the edit was made and Redo to where it left "
        "it at %zu edits beside text atoms, in a named \\block and in a justified paragraph with "
        "protrusion and "
        "glyph scaling, and move none for a setting, as the session's default and as the worker "
        "runs it\n",
        checked);
    return true;
}

/* The last stop of the text before `caret`'s: where Delete joins the paragraph Enter made. */
static bool stop_before(litryn_editor_session *session, litryn_live_edit_target caret,
                        litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop at, stop;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret.anchor, &at) ==
              LITRYN_OK);
    bool found = false;
    size_t best = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            stop.target != at.target && stop.logical <= at.logical &&
            (!found || stop.logical > best || (stop.logical == best && stop.after)))
        {
            *out = caret;
            out->target = stop.target;
            out->anchor = out->focus = i;
            best = stop.logical;
            found = true;
        }
    return found;
}

/* One key at `caret`, as the hosts send it: Backspace and Delete through key_delete, Enter, or a
 * letter typed. Whether it committed; a refusal keeps the bytes. */
static bool key_at(litryn_editor_session *session, litryn_live_edit_target caret, int key,
                   size_t sequence, bool *committed)
{
    litryn_live_report report;
    if (key < 2)
    {
        CHECK(key_delete(session, caret, key == 1, sequence, committed));
        CHECK(!*committed || (litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY));
        return true;
    }
    litryn_editor_command c = {.sequence = sequence,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = caret,
                               .action = key == 2 ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                  : LITRYN_LIVE_EDIT_REPLACE_RANGE};
    if (key == 3)
    {
        c.text = "Z";
        c.length = 1;
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    CHECK(!*committed || (litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                          report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY));
    return true;
}

/* Backspace, Delete, Enter and typing at every caret place of paragraphs holding non-breaking
 * text (`\nobreak{ }`, `\nobreak{1908–1914}`) and curly quotes, of text written beside a `\quote`
 * or `\block` with no blank line between, and of paragraphs beside them with blank lines: each
 * commits, except where EDITING refuses it (`refusals`), and nothing is skipped. Enter removes
 * no byte; Enter then Backspace at the caret it leaves, and Enter then Delete at the end of the
 * paragraph before it, give back the bytes before the Enter exactly. Undo of each restores the
 * bytes, the caret where the key was pressed, as the session's default and as the worker runs it,
 * equal to cold. */
static bool keys_edit_at_every_stop(void)
{
    static const char *const documents[] = {
        "\\document(align: justify, first-indent: 18pt, word-spacing: (min: 67%, max: 150%),\n"
        "  glyph-scaling: (min: 98%, max: 102%), protrusion: true)\n"
        "\\paginate(story){\xe2\x80\x9cYou will want the fourth box,\xe2\x80\x9d said "
        "Mrs.\\nobreak{ }Halvorsen, who had kept the key. \xe2\x80\x9c"
        "Everyone wants it.\xe2\x80\x9d}\n",
        "\\paginate(story){The years \\strong{1908} and the \\emph{war} and "
        "\\nobreak{1908\xe2\x80\x93"
        "1914} and \xe2\x80\x9cthe war\xe2\x80\x9d were the catalogue\xe2\x80\x99s.}\n",
        "\\paginate(story){The ribbon came away easily, folded twice:\n\\quote{Do not throw these "
        "out.}\nNobody could say who wrote it.}\n",
        "\\paginate(story){The ribbon came away.\n\n\\quote{Do not throw these out.}\n\nNobody "
        "wrote it.}\n",
        "\\style(opening, first-indent: 0pt)\n\\paginate(story){\\block(opening){At nine. Yet "
        "the papers.}\n\nYou will want it.\n\\block{The second box.}\nAfter it.}\n",
    };

    /* Backspace at the story's start and Delete at its end, which change nothing. Joins across a
     * `\quote`'s or `\block`'s edge and Enter at a block's text edge commit (EDITING "Joins"). */
    static const struct
    {
        size_t document;
        int key;
        size_t at;
        bool after;
    } refusals[] = {
        {0, 0, 0, false}, {1, 0, 0, false}, {2, 0, 0, false}, {3, 0, 0, false}, {4, 0, 0, false},
        {1, 1, 84, true}, {2, 1, 95, true}, {3, 1, 60, true}, {4, 1, 65, true}, {0, 1, 103, true},
    };

    /* Backspace joining across a block's edge restores two places, the seam and the block's
     * closing or header: Undo leaves the caret at the later one's end (EDITING "Undo and Redo"). */
    static const struct
    {
        size_t document, at;
    } far_undo[] = {{2, 42}, {2, 65}, {3, 21}, {3, 44}, {4, 24}, {4, 41}, {4, 56}};

    static const char *const keys[] = {"Backspace", "Delete",           "Enter",
                                       "typing",    "Enter, Backspace", "Enter, Delete"};
    size_t checked = 0, failed = 0, refused = 0, listed = 0;
    for (size_t i = 0; i < sizeof(refusals) / sizeof(*refusals); ++i)
        listed += refusals[i].key == 2 ? 3 : 1;
    for (size_t d = 0; d < sizeof(documents) / sizeof(*documents); ++d)
    {
        const size_t length = strlen(documents[d]);
        for (int mode = 0; mode < 2; ++mode)
        {
            litryn_live_native_policy worker = worker_policy(false);
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            if (mode)
                policy.native = &worker;
            litryn_editor_session *session;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2031,
                                                          &policy, documents[d], length, NULL, 0,
                                                          NULL, &session) == LITRYN_OK);
            litryn_live_report report;
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            size_t last = 0;
            for (size_t at = 1; at < 400; ++at)
            {
                litryn_live_edit_target t;
                if (stop_after(session, at, &t))
                    last = at;
            }
            size_t sequence = 1;
            for (size_t place = 0; place <= 2 * last + 1; ++place)
            {
                /* Each caret place: the stop after each character, and a stop before one where
                 * no stop after another in its target stands (a paragraph's or scope's start). */
                const size_t at = place / 2;
                const bool after = place % 2 != 0;
                litryn_live_edit_target t, twin;
                if (!stop_on(session, at, after, &t) ||
                    (!after && stop_on(session, at, true, &twin) && twin.target == t.target))
                    continue;
                case_line = (int)(d * 1000 + at);
                for (int key = 0; key < 6; ++key)
                {
                    CHECK(stop_on(session, at, after, &t));
                    bool committed = false, joined = true;
                    size_t steps = 0;
                    CHECK(key_at(session, t, key < 4 ? key : 2, sequence++, &committed));
                    steps += committed;
                    if (committed && key >= 2 && key != 3)
                    {
                        /* Enter only inserts: every byte of the original stays. */
                        size_t now = 0, prefix = 0, suffix = 0;
                        const unsigned char *bytes = litryn_editor_session_bytes(session, &now);
                        while (prefix < length && prefix < now &&
                               bytes[prefix] == (unsigned char)documents[d][prefix])
                            ++prefix;
                        while (suffix < length - prefix && suffix < now - prefix &&
                               bytes[now - 1 - suffix] ==
                                   (unsigned char)documents[d][length - 1 - suffix])
                            ++suffix;
                        CHECK(prefix + suffix == length);
                        if (key >= 4)
                        {
                            /* Backspace at the caret Enter left, or Delete at the end of the
                             * paragraph before it. */
                            litryn_live_edit_target caret;
                            joined = relocated_caret(session, &caret) &&
                                     (key == 4 || stop_before(session, caret, &caret));
                            if (joined)
                                CHECK(key_at(session, caret, key == 5, sequence++, &joined));
                            steps += joined;
                            bytes = litryn_editor_session_bytes(session, &now);
                            joined = joined && now == length && !memcmp(bytes, documents[d], now);
                        }
                    }
                    bool listed_refusal = false;
                    for (size_t i = 0; i < sizeof(refusals) / sizeof(*refusals); ++i)
                        listed_refusal |=
                            refusals[i].document == d && refusals[i].at == at &&
                            refusals[i].after == after &&
                            (refusals[i].key == key || (refusals[i].key == 2 && key >= 4));
                    refused += listed_refusal && !committed;
                    if (committed == listed_refusal || !joined)
                    {
                        fprintf(stderr, "keys: document %zu mode %d %s at %zu%s: %s\n", d, mode,
                                keys[key], at, after ? "" : " (before)",
                                !committed ? "refused"
                                : !joined  ? "not joined back"
                                           : "not refused");
                        ++failed;
                    }
                    size_t undone = SIZE_MAX;
                    for (size_t step = 0; step < steps; ++step)
                        if (!history_caret(session, sequence++, false, &undone))
                        {
                            fprintf(stderr,
                                    "keys: document %zu mode %d %s at %zu: Undo left no "
                                    "caret\n",
                                    d, mode, keys[key], at);
                            ++failed;
                            undone = at;
                        }
                    CHECK(bytes_are(session, documents[d]));
                    /* Delete's Undo leaves it past the text it restores. */
                    bool far = false;
                    for (size_t i = 0; i < sizeof(far_undo) / sizeof(*far_undo); ++i)
                        far |= key == 0 && far_undo[i].document == d && far_undo[i].at == at &&
                               undone > at;
                    if (steps && key != 1 && key != 5 && undone != at && !far)
                    {
                        fprintf(stderr, "keys: document %zu mode %d %s at %zu: Undo caret %zu\n", d,
                                mode, keys[key], at, undone);
                        ++failed;
                    }
                    ++checked;
                }
            }
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  equals_cold(session, &report));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count);
        }
    }
    CHECK(!failed && refused == 2 * listed);
    printf("PASS Backspace, Delete, Enter, typing and Enter's joins at %zu caret places of "
           "paragraphs with non-breaking text and curly quotes and beside a \\quote or \\block "
           "commit, or refuse where EDITING refuses them, and Undo restores each, as the session's "
           "default and as the worker runs it\n",
           checked);
    return true;
}

/* Strong or Emphasis (`wrapper`) set or cleared (`state`) on the source selection `[`…`]` of
 * `marked`, as the Source selection sends it (UTF-16 units). The resulting bytes in `out` and
 * whether it committed: a commit equals cold and is one Undo step, Redo exact; a refusal keeps
 * every byte. */
/* `shape`, a command on the selection `[`…`]` marks in `marked` (`[]` a caret), made on the
 * source without the marks: its bytes after in `out`, *committed when it committed; Undo restores
 * the source and Redo the result exactly, and the result is what a cold build of it composes. */
static bool command_marked(const char *marked, const litryn_editor_command *shape, char *out,
                           size_t out_size, bool *committed)
{
    char source[1024];
    const char *from_mark = strchr(marked, '[');
    const char *to_mark = strchr(marked, ']');
    CHECK(from_mark && to_mark && from_mark < to_mark && strlen(marked) < sizeof(source));
    const size_t from_byte = (size_t)(from_mark - marked);
    const size_t to_byte = (size_t)(to_mark - marked) - 1;
    snprintf(source, sizeof(source), "%.*s%.*s%s", (int)from_byte, marked,
             (int)(to_mark - from_mark - 1), from_mark + 1, to_mark + 1);
    size_t from = 0, to = 0;
    for (size_t i = 0; i < to_byte; ++i)
    {
        const unsigned char byte = (unsigned char)source[i];
        const size_t units = (byte & 0xc0u) == 0x80u ? 0 : byte >= 0xf0u ? 2 : 1;
        from += i < from_byte ? units : 0;
        to += units;
    }
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2036, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_editor_command c = *shape;
    c.sequence = 1;
    c.revision = litryn_editor_session_state(session).revision;
    if (shape->format_visual)
    {
        /* On the page: the shape's from and to are the selection's logical stops. */
        litryn_live_edit_target focus;
        CHECK(stop_target(session, shape->from, false, &c.target));
        CHECK(shape->to == shape->from || stop_target(session, shape->to, true, &focus));
        c.target.focus = shape->to == shape->from ? c.target.anchor : focus.anchor;
    }
    else
    {
        c.from = from;
        c.to = to;
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *committed = receipt.status == LITRYN_OK && receipt.update.committed;
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    CHECK(length < out_size);
    memcpy(out, bytes, length);
    out[length] = 0;
    if (*committed)
    {
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        CHECK(undo_step(session, 2, false, &report) && bytes_are(session, source));
        CHECK(undo_step(session, 3, true, &report) && bytes_are(session, out));
    }
    else
    {
        CHECK(bytes_are(session, source));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

static bool format_marked(const char *marked, litryn_authored_wrapper_kind wrapper,
                          litryn_authored_edit_wrapper_state state, char *out, size_t out_size,
                          bool *committed)
{
    const litryn_editor_command c = {
        .kind = LITRYN_EDITOR_SET_FORMAT, .wrapper = wrapper, .wrapper_state = state};
    return command_marked(marked, &c, out, out_size, committed);
}

/* Select, then apply (EDITOR_APP "Select, then apply"): Strong and Emphasis on a selection across
 * paragraphs, a heading's among them, cover exactly the selected text of each paragraph, one scope
 * in each, one Undo step. */
static bool format_across_paragraphs(void)
{
    static const struct
    {
        const char *marked;
        litryn_authored_wrapper_kind wrapper;
        litryn_authored_edit_wrapper_state state;
        const char *expected; /* NULL: refused. */
    } cases[] = {
        /* A heading's text is strong by its style: Strong writes only the paragraph's. */
        {"\\paginate(text){\\heading{The [title}\n\nBody te]xt.}\n", LITRYN_AUTHORED_WRAPPER_STRONG,
         LITRYN_AUTHORED_EDIT_WRAPPER_ON,
         "\\paginate(text){\\heading{The title}\n\n\\strong{Body te}xt.}\n"},
        {"\\paginate(text){\\heading{The [title}\n\nBody te]xt.}\n",
         LITRYN_AUTHORED_WRAPPER_EMPHASIS, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
         "\\paginate(text){\\heading{The \\emph{title}}\n\n\\emph{Body te}xt.}\n"},
        {"\\paginate(text){[Fo]\\emph{ur} five.}\n", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         LITRYN_AUTHORED_EDIT_WRAPPER_ON, "\\paginate(text){\\emph{Four} five.}\n"},
        {"\\paginate(text){\\emph{ab}[cd] e.}\n", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         LITRYN_AUTHORED_EDIT_WRAPPER_ON, "\\paginate(text){\\emph{abcd} e.}\n"},
        {"\\paginate(text){[a \\emph{b} c].}\n", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         LITRYN_AUTHORED_EDIT_WRAPPER_ON, "\\paginate(text){\\emph{a b c}.}\n"},
        {"\\paginate(text){\\strong{[a} b].}\n", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         LITRYN_AUTHORED_EDIT_WRAPPER_ON, "\\paginate(text){\\emph{\\strong{a} b}.}\n"},
        /* Three paragraphs, the middle one whole, the last's start meeting a scope it merges with.
         */
        {"\\paginate(text){One [two.\n\nThree.\n\nFo]\\emph{ur} five.}\n",
         LITRYN_AUTHORED_WRAPPER_EMPHASIS, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
         "\\paginate(text){One \\emph{two.}\n\n\\emph{Three.}\n\n\\emph{Four} five.}\n"},
        /* Cleared from each paragraph that has it, a heading's bold, its style's, by the property
         * written over it. */
        {"\\paginate(text){\\heading{[Title}\n\n\\strong{Body]}}\n", LITRYN_AUTHORED_WRAPPER_STRONG,
         LITRYN_AUTHORED_EDIT_WRAPPER_OFF,
         "\\paginate(text){\\heading{\\format(font-weight: 400){Title}}\n\nBody}\n"},
        /* Strong again on what the first case made: all of it strong, so all of it cleared. */
        {"\\paginate(text){\\heading{The [title}\n\n\\strong{Body te]}xt.}\n",
         LITRYN_AUTHORED_WRAPPER_STRONG, LITRYN_AUTHORED_EDIT_WRAPPER_OFF,
         "\\paginate(text){\\heading{The \\format(font-weight: 400){title}}\n\nBody text.}\n"},
        {"\\paginate(text){\\emph{[One}\n\nTwo \\emph{three]}}\n", LITRYN_AUTHORED_WRAPPER_EMPHASIS,
         LITRYN_AUTHORED_EDIT_WRAPPER_OFF, "\\paginate(text){One\n\nTwo three}\n"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char out[1024];
        bool committed = false;
        CHECK(format_marked(cases[i].marked, cases[i].wrapper, cases[i].state, out, sizeof(out),
                            &committed));
        const bool expected =
            cases[i].expected ? committed && !strcmp(out, cases[i].expected) : !committed;
        if (!expected)
        {
            fprintf(stderr, "across paragraphs %zu: %s\n got  %s\n want %s\n", i,
                    committed ? "committed" : "refused", out,
                    cases[i].expected ? cases[i].expected : "(refused)");
        }
        CHECK(expected);
    }
    printf("PASS Strong and Emphasis across paragraphs, a heading's among them, cover the selected "
           "text of each, one Undo step\n");
    return true;
}

/* A header is one text of the source, however many pages show it: words selected there take a
 * format as any other. */
static bool format_repeated_text(void)
{
    static const struct
    {
        const char *marked, *expected;
    } cases[] = {
        {"\\document(header: {[Chapter] \\page-number})\n\\paginate(text){One.}\n",
         "\\document(header: {\\strong{Chapter} \\page-number})\n\\paginate(text){One.}\n"},
        {"\\document(header: {[Chapter] \\page-number})\n\\paginate(text){One.\n\n"
         "\\block(break-before: page){Two.}\n\n\\block(break-before: page){Three.}}\n",
         "\\document(header: {\\strong{Chapter} \\page-number})\n\\paginate(text){One.\n\n"
         "\\block(break-before: page){Two.}\n\n\\block(break-before: page){Three.}}\n"},
        {"\\document(header: {Head}, footer: {The [foot]})\n\\paginate(text){One.\n\n"
         "\\block(break-before: page){Two.}}\n",
         "\\document(header: {Head}, footer: {The \\strong{foot}})\n\\paginate(text){One.\n\n"
         "\\block(break-before: page){Two.}}\n"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char out[1024];
        bool committed = false;
        CHECK(format_marked(cases[i].marked, LITRYN_AUTHORED_WRAPPER_STRONG,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, out, sizeof(out), &committed));
        if (!committed || strcmp(out, cases[i].expected))
        {
            fprintf(stderr, "repeated text %zu: %s\n got  %s\n", i,
                    committed ? "committed" : "refused", out);
        }
        CHECK(committed && !strcmp(out, cases[i].expected));
    }
    /* The other value has no page, hence no targets. The range still crosses its edge. */
    char out[1024];
    bool committed = false;
    CHECK(format_marked("\\paginate(t, header: (first: {On[e.}, rest: {Tw]o.})){Body.}\n",
                        LITRYN_AUTHORED_WRAPPER_STRONG, LITRYN_AUTHORED_EDIT_WRAPPER_ON, out,
                        sizeof(out), &committed));
    CHECK(!committed);
    printf("PASS a header or footer's words selected in the source take a format, on any number of "
           "pages\n");
    return true;
}

/* Formats of text that no wrapper can stand in or round (EDITING "Formatting"): a whole
 * `\\verbatim` takes them among its own options, and a `\\verb` a mark parted is one again
 * without it. */
static bool format_code(void)
{
    enum
    {
        S = LITRYN_AUTHORED_WRAPPER_STRONG,
        U = LITRYN_AUTHORED_WRAPPER_UNDERLINE,
        P = LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT,
        ON = LITRYN_AUTHORED_EDIT_WRAPPER_ON,
        OFF = LITRYN_AUTHORED_EDIT_WRAPPER_OFF
    };

    static const struct
    {
        const char *marked;
        unsigned wrapper, state;
        const char *expected; /* NULL: nothing written. */
    } cases[] = {
        {"\\paginate(text){\\verbatim{\n[a b\n  c]\n}}\n", S, ON,
         "\\paginate(text){\\verbatim(font-weight: 700){\na b\n  c\n}}\n"},
        {"\\paginate(text){\\verbatim(font-weight: 700, font-size: 9pt){\n[a b]\n}}\n", S, OFF,
         "\\paginate(text){\\verbatim(font-size: 9pt){\na b\n}}\n"},
        {"\\style(loud, font-weight: 700)\n\\paginate(text){\\verbatim(style: loud){\n[a "
         "b]\n}}\n",
         S, OFF,
         "\\style(loud, font-weight: 700)\n\\paginate(text){\\verbatim(style: loud, "
         "font-weight: 400){\na b\n}}\n"},
        {"\\paginate(text){On[e.\n\n\\verbatim{\na b\n}\n\nTw]o.}\n", U, ON,
         "\\paginate(text){On\\underline{e.}\n\n\\verbatim(underline: true){\na b\n}\n\n"
         "\\underline{Tw}o.}\n"},
        {"\\paginate(text){\\verbatim{\n[a] b\n}}\n", S, ON, NULL},
        {"\\paginate(text){\\verbatim{\n[a b]\n}}\n", P, ON, NULL},
        {"\\paginate(text){\\verb{a }\\strong{\\verb{[b]}}\\verb{ c}.}\n", S, OFF,
         "\\paginate(text){\\verb{a b c}.}\n"},
        {"\\paginate(text){[a]\\strong{\\verb{b}}\\verb(style: k){c}.}\n\\style(k, italic: true)\n",
         S, ON,
         "\\paginate(text){\\strong{a\\verb{b}}\\verb(style: k){c}.}\n\\style(k, italic: true)\n"},
    };

    bool every = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char out[1024];
        bool committed = false;
        CHECK(format_marked(cases[i].marked, (litryn_authored_wrapper_kind)cases[i].wrapper,
                            (litryn_authored_edit_wrapper_state)cases[i].state, out, sizeof(out),
                            &committed));
        const bool expected =
            cases[i].expected ? committed && !strcmp(out, cases[i].expected) : !committed;
        if (!expected)
        {
            fprintf(stderr, "format of code %zu: %s\n got  %s\n want %s\n", i,
                    committed ? "committed" : "refused", out,
                    cases[i].expected ? cases[i].expected : "(nothing written)");
        }
        every &= expected;
    }
    CHECK(every);
    puts("PASS a whole \\verbatim takes a format among its own options, and a \\verb a mark parted "
         "is one again without it");
    return true;
}

/* Paragraph kinds (EDITING "Paragraph kinds"): every paragraph a selection touches becomes a
 * heading or body text, or all of them one list or one quote, each paragraph's bytes kept exact,
 * formatting included, in one Undo step; a heading changes its level; what would not parse
 * refuses. */
static bool paragraph_kinds(void)
{
    enum
    {
        H = LITRYN_LIVE_KIND_HEADING,
        L = LITRYN_LIVE_KIND_LIST,
        N = LITRYN_LIVE_KIND_NUMBERED,
        Q = LITRYN_LIVE_KIND_QUOTE,
        B = LITRYN_LIVE_KIND_BODY
    };

    static const struct
    {
        const char *marked;
        unsigned kind, level;
        const char *expected; /* NULL: nothing written. */
    } cases[] = {
        /* A caret makes its paragraph a heading; level 1 is not written. */
        {"\\paginate(text){One.\n\nT[]wo.\n\nThree.}\n", H, 1,
         "\\paginate(text){One.\n\n\\heading{Two.}\n\nThree.}\n"},
        /* Three lines and Heading 2: three headings, their formatting kept. */
        {"\\paginate(text){[One \\strong{bold}.\n\nTwo.\n\nThr]ee.}\n", H, 2,
         "\\paginate(text){\\heading(level: 2){One \\strong{bold}.}\n\n"
         "\\heading(level: 2){Two.}\n\n\\heading(level: 2){Three.}}\n"},
        /* A heading among them changes only its level; one already that level is left. */
        {"\\paginate(text){\\heading{[One}\n\nTwo.\n\n\\heading(level: 2){Thr]ee}}\n", H, 2,
         "\\paginate(text){\\heading(level: 2){One}\n\n\\heading(level: 2){Two.}\n\n"
         "\\heading(level: 2){Three}}\n"},
        {"\\paginate(text){\\heading(level: 2){T[]wo}}\n", H, 1,
         "\\paginate(text){\\heading{Two}}\n"},
        {"\\paginate(text){\\heading(level: 2){T[]wo}}\n", H, 2, NULL},
        /* Body text: out of their headings and quotes, paragraphs still. */
        {"\\paginate(text){[\\heading{One}\n\n\\quote{Tw]o}\n\nThree.}\n", B, 0,
         "\\paginate(text){One\n\nTwo\n\nThree.}\n"},
        {"\\paginate(text){\\hea[]ding{One}\r\nTwo.}\r\n", B, 0,
         "\\paginate(text){One\r\n\r\nTwo.}\r\n"},
        {"\\paginate(text){T[]wo}\n", B, 0, NULL},
        {"\\paginate(text){\\heading(a)[]{One}}\n", H, 2,
         "\\paginate(text){\\heading(a, level: 2){One}}\n"},
        {"\\paginate(text){\\heading(a)[] {One}}\n", H, 2,
         "\\paginate(text){\\heading(a, level: 2) {One}}\n"},
        /* A header has its own paragraphs. Its commands leave the body below unchanged. */
        {"\\paginate(text, header: {He[]ad}){One.}\n", H, 2,
         "\\paginate(text, header: {\\heading(level: 2){Head}}){One.}\n"},
        {"\\paginate(text, header: {He[]ad}){\\heading{One}}\n", B, 0, NULL},
        {"\\paginate(text, header: {[]}){One.}\n", L, 0,
         "\\paginate(text, header: {\\list{\n  \\item{}\n}}){One.}\n"},
        /* A quote in the first footer leaves that for later pages alone. */
        {"\\paginate(text, footer: (first: {Pa[]ge \\page-number}, rest: {Other})){Body.}\n", Q, 0,
         "\\paginate(text, footer: (first: {\\quote{Page \\page-number}}, rest: "
         "{Other})){Body.}\n"},
        /* Inside one value, a single quote holds the selected paragraphs. */
        {"\\paginate(text, footer: (first: {On[e.\n\nTw]o.}, rest: {Other})){Body.}\n", Q, 0,
         "\\paginate(text, footer: (first: {\\quote{One.\n\nTwo.}}, rest: {Other})){Body.}\n"},
        {"\\document(header: {On[e.\n\nTw]o.})\n\\paginate(t){Body.}\n", Q, 0,
         "\\document(header: {\\quote{One.\n\nTwo.}})\n\\paginate(t){Body.}\n"},
        {"\\page(p, footer: {On[e.\n\nTw]o.}){}\n", Q, 0,
         "\\page(p, footer: {\\quote{One.\n\nTwo.}}){}\n"},
        {"\\paginate(t){Body.\n\n\\page(p, header: {On[e.\n\nTw]o.}){}\n\nLast.}\n", Q, 0,
         "\\paginate(t){Body.\n\n\\page(p, header: {\\quote{One.\n\nTwo.}}){}\n\nLast.}\n"},
        {"\\paginate(t){Body.\n\n\\page(p, footer: {On[e.\n\nTw]o.}){}\n\nLast.}\n", L, 0,
         "\\paginate(t){Body.\n\n\\page(p, footer: {\\list{\n  \\item{One.}\n  "
         "\\item{Two.}\n}}){}\n\nLast.}\n"},
        {"\\paginate(t, header: {On[e.\n\nTw]o.}){Body.}\n", L, 0,
         "\\paginate(t, header: {\\list{\n  \\item{One.}\n  \\item{Two.}\n}}){Body.}\n"},
        {"\\document(footer: (first: {\\block(align: end){Pa[]ge \\page-number}}, rest: "
         "{Other}))\n\\paginate(t){Body.}\n",
         Q, 0,
         "\\document(footer: (first: {\\quote{\\block(align: end){Page \\page-number}}}, rest: "
         "{Other}))\n\\paginate(t){Body.}\n"},
        {"\\paginate(t, header: {\\heading{On[e}\n\nTw]o.}){Body.}\n", Q, 0,
         "\\paginate(t, header: {\\quote{\\heading{One}\n\nTwo.}}){Body.}\n"},
        {"\\paginate(t, header: {\\block(align: end){On[e.\n\nTw]o.}}){Body.}\n", Q, 0,
         "\\paginate(t, header: {\\block(align: end){\\quote{One.\n\nTwo.}}}){Body.}\n"},
        {"\\paginate(t, header: {\\quote{On[e.\n\nTw]o.}}){Body.}\n", Q, 0,
         "\\paginate(t, header: {One.\n\nTwo.}){Body.}\n"},
        /* Both ends in the same version, through a mark's braces. */
        {"\\paginate(t, header: (first: {On[e.\\emph{ Tw]o.}}, rest: {Other})){Body.}\n", H, 1,
         "\\paginate(t, header: (first: {\\heading{One.\\emph{ Two.}}}, rest: {Other})){Body.}\n"},
        /* A Source range cannot cross the value's braces, even where one side has no page. */
        {"\\paginate(t, header: (first: {On[e.}, rest: {Tw]o.})){Body.}\n", Q, 0, NULL},
        {"\\paginate(t, header: {On[e.}, footer: {Tw]o.}){Body.}\n", Q, 0, NULL},
        {"\\paginate(t, header: {On[e.}){Bo]dy.}\n", Q, 0, NULL},
        {"\\paginate(t, header: (first: {One.}, rest: {Tw[]o.})){Body.}\n", Q, 0, NULL},
        {"\\paginate(t, header: (first: {One.}, rest: {Tw[o.})){Bo]dy.}\n", H, 1, NULL},
        {"\\paginate(t, header: (rest: {On[e.}, first: {Tw]o.})){Body.}\n", L, 0, NULL},
        {"\\paginate(t, header: {On[e.}, footer: {}){]Body.}\n", Q, 0, NULL},
        {"\\paginate(t){One.\n\n\\page(p, footer: {On[e.}){}\n\nTw]o.}\n", Q, 0, NULL},
        /* A page inside the paginate is a left page. The right header has no copy, but
         * its boundaries still separate a selection there from the surrounding text. */
        {"\\document(binding: left, first-page: right)\n"
         "\\paginate(t){Head.\n\n\\page(p, header: (left: {Le[]ft}, right: {Other})){}\n\nTail.}\n",
         Q, 0,
         "\\document(binding: left, first-page: right)\n"
         "\\paginate(t){Head.\n\n\\page(p, header: (left: {\\quote{Left}}, right: "
         "{Other})){}\n\nTail.}\n"},
        {"\\document(binding: left, first-page: right)\n"
         "\\paginate(t){Head.\n\n\\page(p, header: (left: {Left}, right: {Ot[]her})){}\n\nTail.}\n",
         Q, 0, NULL},
        {"\\document(binding: left, first-page: right)\n"
         "\\paginate(t){Head.\n\n\\page(p, header: (left: {Left}, right: {Ot[her})){}\n\nTa]il.}\n",
         Q, 0, NULL},
        {"\\document(binding: left, first-page: right)\n"
         "\\paginate(t){He[ad.\n\n\\page(p, header: (right: {Ot]her})){}\n\nTail.}\n",
         Q, 0, NULL},
        /* An unused artwork has no targets either. Do not let either end slip into the
         * visible story next to its frame. */
        {"\\artwork(card){\\frame(box, width: 3in, height: 1in){He[ad.}}\n"
         "\\paginate(t){Ta]il.}\n",
         Q, 0, NULL},
        {"\\paginate(t){He[ad.}\n"
         "\\artwork(card){\\frame(box, width: 3in, height: 1in){Ta]il.}}\n",
         L, 0, NULL},
        {"\\artwork(card){\\frame(box, width: 3in, height: 1in){Head.}}\n"
         "\\paginate(t){[\\strong{Tail.}]}\n",
         Q, 0,
         "\\artwork(card){\\frame(box, width: 3in, height: 1in){Head.}}\n"
         "\\paginate(t){\\quote{\\strong{Tail.}}}\n"},
        /* A range at the edges of a command in the value includes its source spelling. */
        {"\\paginate(t, header: {[\\emph{One.}]}){Body.}\n", Q, 0,
         "\\paginate(t, header: {\\quote{\\emph{One.}}}){Body.}\n"},
        /* A list: one item a paragraph, one to a line. */
        {"\\paginate(text){Lead.\n\n[One \\emph{a}.\n\nTwo.\n\nThr]ee.}\n", L, 0,
         "\\paginate(text){Lead.\n\n\\list{\n  \\item{One \\emph{a}.}\n  \\item{Two.}\n"
         "  \\item{Three.}\n}}\n"},
        {"\\paginate(text){On[]e.}\n", N, 0,
         "\\paginate(text){\\list(kind: numbered){\n  \\item{One.}\n}}\n"},
        /* A \\verbatim is one paragraph: an item or a quote holds it whole, and it is no heading.
         */
        {"\\paginate(text){[One.\n\n\\verbatim{a {b}}\n\nThr]ee.}\n", L, 0,
         "\\paginate(text){\\list{\n  \\item{One.}\n  \\item{\\verbatim{a {b}}}\n"
         "  \\item{Three.}\n}}\n"},
        {"\\paginate(text){[One.\n\n\\verbatim{a {b}}\n\nThr]ee.}\n", Q, 0,
         "\\paginate(text){\\quote{One.\n\n\\verbatim{a {b}}\n\nThree.}}\n"},
        {"\\paginate(text){[One.\n\n\\verbatim{a {b}}\n\nThr]ee.}\n", H, 1,
         "\\paginate(text){\\heading{One.}\n\n\\verbatim{a {b}}\n\n\\heading{Three.}}\n"},
        {"\\paginate(text){\\verbatim{a [b] c}}\n", H, 1, NULL},
        /* An item's id is its item's (LANGUAGE "\\list, \\item") and goes with it. */
        {"\\paginate(text){\\list{\n\\item(far){O[]ne.}\n}\n\nSee \\ref(far).}\n", L, 0,
         "\\paginate(text){One.\n\nSee \\ref(far).}\n"},
        /* Items already of that kind leave their list, as Word's button toggles: the list closes
         * before them and opens again after them. */
        {"\\paginate(text){\\list{\n\\item{[One.}\n\\item{Tw]o.}\n}}\n", L, 0,
         "\\paginate(text){One.\n\nTwo.}\n"},
        {"\\paginate(text){\\list{\n\\item{One.}\n\\item{T[]wo.}\n\\item{Three.}\n}}\n", L, 0,
         "\\paginate(text){\\list{\n\\item{One.}\n}\n\nTwo.\n\n\\list{\n\\item{Three.}\n}}\n"},
        {"\\paginate(text){\\list{\n\\item{O[]ne.}\n\\item{Two.}\n}\n\nEnd.}\n", L, 0,
         "\\paginate(text){One.\n\n\\list{\n\\item{Two.}\n}\n\nEnd.}\n"},
        /* A nested item leaves its own list, a paragraph of the item round it. */
        {"\\paginate(text){\\list{\n\\item{One.\n\\list{\\item{I[]n.}}}\n}}\n", L, 0,
         "\\paginate(text){\\list{\n\\item{One.\n\nIn.}\n}}\n"},
        /* Its list written among a paragraph's lines: the text stays apart from them. */
        {"\\paginate(text){Lead\n\\list{\\item{O[]ne.}}\nend.}\n", L, 0,
         "\\paginate(text){Lead\n\nOne.\n\nend.}\n"},
        /* An item's own options stay on its text, but for how far in from its list's it stands. */
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\list{\\item(align: end, start-indent: "
         "10mm, style: lead){O[]ne.}}}\n",
         L, 0,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead, align: end){One.}}\n"},
        /* A comment line between two items stays. */
        {"\\paginate(text){\\list{\n\\item{[One.}\n-- note\n\\item{Tw]o.}\n}}\n", L, 0,
         "\\paginate(text){One.\n\n-- note\nTwo.}\n"},
        /* One behind an item goes with it, on a line of its own below its words then, as text has
         * comments only there; one behind the list's opening brace is the list's. */
        {"\\paginate(text){\\list{ -- a\n\\item{[One.} -- b\n\\item{Tw]o.} -- c\n}\n\nEnd.}\n", L,
         0, "\\paginate(text){\n-- a\nOne.\n-- b\n\nTwo.\n-- c\n\nEnd.}\n"},
        {"\\paginate(text){Lead.\n\n\\list{\n\\item{One.} -- b\n\\item{T[]wo.} -- c\n"
         "\\item{Three.} -- d\n}}\n",
         L, 0,
         "\\paginate(text){Lead.\n\n\\list{\n\\item{One.} -- b\n}\n\nTwo.\n-- c\n\n\\list{\n"
         "\\item{Three.} -- d\n}}\n"},
        {"\\paginate(text){Lead.\n\n\\list{ -- a\n\\item{O[]ne.}\n\\item{Two.}\n}}\n", L, 0,
         "\\paginate(text){Lead.\n\nOne.\n\n\\list{ -- a\n\\item{Two.}\n}}\n"},
        {"\\paginate(text){Lead\n\\list{ -- a\n\\item{O[]ne.}\n\\item{Two.}\n}\nend.}\n", L, 0,
         "\\paginate(text){Lead\n\nOne.\n\n\\list{ -- a\n\\item{Two.}\n}\nend.}\n"},
        {"\\paginate(text){Lead\n\\list{\n-- a\n\\item{O[]ne.}\n\\item{Two.}\n}\nend.}\n", L, 0,
         "\\paginate(text){Lead\n\n-- a\nOne.\n\n\\list{\n\\item{Two.}\n}\nend.}\n"},
        /* One without a space after its hyphens is none in text: it gets one there. */
        {"\\paginate(text){\\list{\n\\item{One.} --b\n\\item{T[]wo.} --c\n}\n\nEnd.}\n", L, 0,
         "\\paginate(text){\\list{\n\\item{One.} --b\n}\n\nTwo.\n-- c\n\nEnd.}\n"},
        /* Items of the other kind: their list changes whole, without the options it cannot take. */
        {"\\paginate(text){\\list{\n\\item{O[]ne.}\n\\item{Two.}\n}}\n", N, 0,
         "\\paginate(text){\\list(kind: numbered){\n\\item{One.}\n\\item{Two.}\n}}\n"},
        {"\\paginate(text){\\list(kind: numbered, start: 3){\n\\item{O[]ne.}\n}}\n", L, 0,
         "\\paginate(text){\\list{\n\\item{One.}\n}}\n"},
        /* Items and paragraphs together become one list, the list's own options kept. */
        {"\\paginate(text){On[e.\n\n\\list(kind: numbered, start: 3){\n\\item{Two.}\n}\n\n"
         "Thr]ee.}\n",
         N, 0,
         "\\paginate(text){\\list(kind: numbered, start: 3){\n\\item{One.}\n\\item{Two.}\n"
         "\\item{Three.}\n}}\n"},
        {"\\paginate(text){\\list{\n\\item{O[ne.}\n}\n\nTw]o.\n\nEnd.}\n", N, 0,
         "\\paginate(text){\\list(kind: numbered){\n\\item{One.}\n\\item{Two.}\n}\n\nEnd.}\n"},
        {"\\paginate(text){\\list{\n\\item{O[ne.}\n}\n\n\\list(kind: numbered){\n\\item{Tw]o.}\n}}"
         "\n",
         L, 0, "\\paginate(text){\\list{\n\\item{One.}\n\\item{Two.}\n}}\n"},
        /* A quote round all of them, the paragraphs between kept. */
        {"\\paginate(text){Lead.\n\n[One.\n\nTw]o.\n\nEnd.}\n", Q, 0,
         "\\paginate(text){Lead.\n\n\\quote{One.\n\nTwo.}\n\nEnd.}\n"},
        /* A comment line between two paragraphs stays between their items. */
        {"\\paginate(text){[One.\n-- note\n\nTw]o.}\n", L, 0,
         "\\paginate(text){\\list{\n  \\item{One.}\n-- note\n\n  \\item{Two.}\n}}\n"},
        /* A quote round a heading and the paragraph after it. */
        {"\\paginate(text){\\heading{O[ne}\n\nTw]o.}\n", Q, 0,
         "\\paginate(text){\\quote{\\heading{One}\n\nTwo.}}\n"},
        /* A mark ends before the blank line, and the body with the first brace: what the mark was
         * to hold stands as written, and the other paragraph is made one. */
        {"\\paginate(text){\\emph{[One.\n\nTwo.]}}\n", H, 1,
         "\\paginate(text){\\emph{One.\n\n\\heading{Two.}}}\n"},
        /* A story's first and last paragraphs, their body's braces left round them. */
        {"\\paginate(text){F[]irst one.\n\nMiddle.\n\nLast one.}\n", L, 0,
         "\\paginate(text){\\list{\n  \\item{First one.}\n}\n\nMiddle.\n\nLast one.}\n"},
        {"\\paginate(text){First one.\n\nMiddle.\n\nLa[]st one.}\n", Q, 0,
         "\\paginate(text){First one.\n\nMiddle.\n\n\\quote{Last one.}}\n"},
        /* A paragraph over lines keeps them. */
        {"\\paginate(text){A long\nti[]tle}\n", H, 2,
         "\\paginate(text){\\heading(level: 2){A long\ntitle}}\n"},
        /* Crlf source writes its own line ending. */
        {"\\paginate(text){[One.\r\n\r\nTw]o.}\r\n", L, 0,
         "\\paginate(text){\\list{\r\n  \\item{One.}\r\n  \\item{Two.}\r\n}}\r\n"},
        /* A Source caret on a heading's header, or at either end of its text. */
        {"\\paginate(text){\\h[]eading{Title}}\n", H, 2,
         "\\paginate(text){\\heading(level: 2){Title}}\n"},
        {"\\paginate(text){[]\\heading(level: 3){Title}}\n", H, 1,
         "\\paginate(text){\\heading{Title}}\n"},
        {"\\paginate(text){\\heading{[]Title}}\n", H, 2,
         "\\paginate(text){\\heading(level: 2){Title}}\n"},
        {"\\paginate(text){\\heading{Title[]}}\n", Q, 0,
         "\\paginate(text){\\quote{\\heading{Title}}}\n"},
        /* A heading's own label and options kept; a frame's text takes its heading inside. */
        {"\\paginate(river){\n\\heading(weir, level: 1){Th[e w]eir}\n\nBelow the weir.\n}\n", H, 2,
         "\\paginate(river){\n\\heading(weir, level: 2){The weir}\n\nBelow the weir.\n}\n"},
        {"\\page(plate, size: a6){\\frame(pb, x: 10mm, y: 10mm, width: 40mm, height: "
         "20mm){[Plate]}}"
         "\n",
         H, 2,
         "\\page(plate, size: a6){\\frame(pb, x: 10mm, y: 10mm, width: 40mm, height: "
         "20mm){\\heading(level: 2){Plate}}}\n"},
        /* A paragraph in a block takes its heading inside the block, its item round it. */
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){Co[]ver}}\n", H, 2,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){\\heading(level: "
         "2){Cover}}}\n"},
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){\nCo[]ver\n}}\n", H, 1,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){\n\\heading{Cover}\n}}\n"},
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){Co[]ver}}\n", L, 0,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\list{\n  \\item{\\block(lead){"
         "Cover}}\n}}\n"},
        /* Paragraphs of a block holding several: each its own heading, all of them one list. */
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){[One.\n\nTw]o.}}\n", H, 2,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){\\heading(level: "
         "2){One.}\n\n\\heading(level: 2){Two.}}}\n"},
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){[One.\n\nTw]o.}}\n", L, 0,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead){\\list{\n  \\item{One.}"
         "\n  \\item{Two.}\n}}}\n"},
        /* A list of the kind right beside the paragraphs takes them under its own header; two of
         * different headers stay apart, as does one past a comment or of the other kind. */
        {"\\paginate(text){\\list{\n\\item{A}\n}\n\n[One.\n\nTw]o.}\n", L, 0,
         "\\paginate(text){\\list{\n\\item{A}\n\\item{One.}\n\\item{Two.}\n}}\n"},
        {"\\paginate(text){O[]ne.\n\n\\list(kind: numbered, start: 4){\n\\item{A}\n}}\n", N, 0,
         "\\paginate(text){\\list(kind: numbered, start: 4){\n\\item{One.}\n\\item{A}\n}}\n"},
        {"\\paginate(text){\\list{\n\\item{A}\n}\n\nO[]ne.\n\n\\list{\n\\item{B}\n}}\n", L, 0,
         "\\paginate(text){\\list{\n\\item{A}\n\\item{One.}\n\\item{B}\n}}\n"},
        {"\\paginate(text){\\list(kind: numbered){\\item{A}}\n\nO[]ne.\n\n\\list(kind: numbered, "
         "start: 4){\\item{B}}}\n",
         N, 0,
         "\\paginate(text){\\list(kind: numbered){\\item{A}\n  \\item{One.}\n}\n\n\\list(kind: "
         "numbered, start: 4){\\item{B}}}\n"},
        {"\\paginate(text){\\list{\\item{A\n\n\\list{\\item{B}}}}\n\nO[]ne.}\n", L, 0,
         "\\paginate(text){\\list{\\item{A\n\n\\list{\\item{B}}}\n  \\item{One.}\n}}\n"},
        {"\\paginate(text){\\list{\\item{A}}\n\nO[]ne.}\n", N, 0,
         "\\paginate(text){\\list{\\item{A}}\n\n\\list(kind: numbered){\n  \\item{One.}\n}}\n"},
        {"\\paginate(text){\\list{\\item{A}}\n% Here.\n\nO[]ne.}\n", L, 0,
         "\\paginate(text){\\list{\\item{A}}\n% Here.\n\n\\list{\n  \\item{One.}\n}}\n"},
        /* An item stays one, its heading in it. */
        {"\\paginate(text){\\list{\n\\item{O[]ne.}\n}}\n", H, 2,
         "\\paginate(text){\\list{\n\\item{\\heading(level: 2){One.}}\n}}\n"},
        /* Asked for again, a quote goes. */
        {"\\paginate(text){\\quote{On[]e.\n\nTwo.}}\n", Q, 0, "\\paginate(text){One.\n\nTwo.}\n"},
    };

    bool every = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char out[1024];
        bool committed = false;
        const litryn_editor_command c = {.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
                                         .paragraph_kind =
                                             (litryn_live_paragraph_kind)cases[i].kind,
                                         .level = cases[i].level};
        CHECK(command_marked(cases[i].marked, &c, out, sizeof(out), &committed));
        const bool expected =
            cases[i].expected ? committed && !strcmp(out, cases[i].expected) : !committed;
        if (!expected)
        {
            fprintf(stderr, "paragraph kind %zu: %s\n got  %s\n want %s\n", i,
                    committed ? "committed" : "refused", out,
                    cases[i].expected ? cases[i].expected : "(nothing written)");
        }
        every &= expected;
    }
    CHECK(every);
    printf("PASS headings, lists and quotes over every paragraph a selection touches, bytes kept, "
           "one Undo step\n");
    return true;
}

/* Properties over a selection (EDITING "Properties over a selection"): a text property set on
 * selected text is a `\format` round the selected text of each paragraph it cuts; with a caret it
 * is the paragraph's own; a paragraph field set over several paragraphs is written on each of them;
 * each one Undo step. */
static bool properties_over_selection(void)
{
    static const litryn_editor_command language = {
        .kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
        .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
        .frame_fields = 1,
        .property = {.field = LITRYN_PRESENTATION_LANGUAGE,
                     .text = (const unsigned char *)"fr",
                     .length = 2}};
    static const litryn_editor_command keep = {.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                               .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                               .frame_fields = 2,
                                               .paragraph_field = LITRYN_PUBLISHING_KEEP_TOGETHER,
                                               .paragraph_choice = 1,
                                               .paragraph_length = {{0, 1, false}, {0, 1, false}}};

    static const litryn_editor_command clear = {.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                                .furniture_field = LITRYN_LIVE_PARAGRAPH_CLEAR};
    static const litryn_editor_command unstyle = {
        .kind = LITRYN_EDITOR_PARAGRAPH_FIELDS, .furniture_field = LITRYN_LIVE_PARAGRAPH_NO_STYLE};
    static const litryn_editor_command show_box = {.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                                   .furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_ON};
    static const litryn_editor_command hide_box = {
        .kind = LITRYN_EDITOR_PARAGRAPH_FIELDS, .furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_OFF};

    static const struct
    {
        const char *marked;
        const litryn_editor_command *command;
        size_t from, to;      /* The page's logical stops. */
        const char *expected; /* NULL: refused. */
    } cases[] = {
        {"\\paginate(text){One [two.\n\nThr]ee.}\n", &show_box, 4, 11, NULL},
        {"\\paginate(text){\\block(fill:white,stroke:(top:black),inset:2pt){One []two.}}\n",
         &hide_box, 4, 4, "\\paginate(text){\\block(fill:none,stroke:none,inset:2pt){One two.}}\n"},
        {"\\paginate(text){\\block(stroke:none,fill:none,inset:2pt){One []two.}}\n", &show_box, 4,
         4, "\\paginate(text){\\block(stroke:black,fill:none,inset:2pt){One two.}}\n"},

        /* Overrides cleared, or the style removed, from each paragraph that has one, a block
         * with its last option. */
        {"\\paginate(text){\\block(align: end){One [two.}\n\nThr]ee.}\n", &clear, 4, 11,
         "\\paginate(text){One two.\n\nThree.}\n"},
        {"\\style(lead, font-size: 11pt)\n\\paginate(text){\\block(lead, align: end){One "
         "[two.}\n\nThr]ee.}\n",
         &unstyle, 4, 11,
         "\\style(lead, font-size: 11pt)\n\\paginate(text){\\align(end){One "
         "two.}\n\nThree.}\n"},
        {"\\paginate(text){One [two] three.}\n", &language, 4, 7,
         "\\paginate(text){One \\format(language: \"fr\"){two} three.}\n"},
        {"\\paginate(text){One [two.\n\nThr]ee.}\n", &language, 4, 11,
         "\\paginate(text){One \\format(language: \"fr\"){two.}\n\n"
         "\\format(language: \"fr\"){Thr}ee.}\n"},
        {"\\paginate(text){One []two.\n\nThree.}\n", &language, 4, 4,
         "\\paginate(text){\\block(language: \"fr\"){One two.}\n\nThree.}\n"},
        {"\\paginate(text){One [two.\n\nThr]ee.}\n", &keep, 4, 11,
         "\\paginate(text){\\block(keep-together: true){One two.}\n\n"
         "\\block(keep-together: true){Three.}}\n"},
        {"\\paginate(text){\\heading{One [two}\n\nThr]ee.}\n", &keep, 4, 11,
         "\\paginate(text){\\heading(keep-together: true){One two}\n\n"
         "\\block(keep-together: true){Three.}}\n"},
    };

    bool every = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char out[1024];
        bool committed = false;
        litryn_editor_command c = *cases[i].command;
        c.format_visual = true;
        c.from = cases[i].from;
        c.to = cases[i].to;
        CHECK(command_marked(cases[i].marked, &c, out, sizeof(out), &committed));
        const bool expected =
            cases[i].expected ? committed && !strcmp(out, cases[i].expected) : !committed;
        if (!expected)
        {
            fprintf(stderr, "properties %zu: %s\n got  %s\n want %s\n", i,
                    committed ? "committed" : "refused", out,
                    cases[i].expected ? cases[i].expected : "(nothing written)");
        }
        every &= expected;
    }
    CHECK(every);
    printf("PASS a property over a selection: text properties round the selected text, paragraph "
           "fields on every paragraph touched, one Undo step\n");
    return true;
}

/* The interaction index the browser reads: the publication's units decoded whole. */
static bool published_edit(litryn_editor_session *session, litryn_native_inspection **inspection,
                           litryn_native_edit **edit)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK);
    const litryn_allocator a = litryn_allocator_system();
    const litryn_inspection_limits limits = {200000, 32000000, 1000000, 1000,
                                             10000,  false,    false,   0};
    litryn_vector units = {0}, ends = {0};
    litryn_packet_runs *runs = NULL;
    CHECK(litryn_native_inspection_segments(a, snap.inspection, snap.interaction, 16000000, &units,
                                            &ends) == LITRYN_OK);
    CHECK(litryn_native_inspection_read(a, units.data, units.length, NULL, NULL, 0, 16000000,
                                        limits, inspection, edit, &runs) == LITRYN_OK);
    litryn_packet_runs_destroy(runs);
    litryn_vector_destroy(&ends);
    litryn_vector_destroy(&units);
    return true;
}

/* What a person reaches at note mark k (the kth target holding a single cell: a note's mark is
 * one object cell of its own target) in the index the browser reads: its target and extent; a click
 * on its right half, whether its regions are ordinary, their edit target and nearest components,
 * and the caret it places; Right from before it and Left from there. */
typedef struct mark_answer
{
    size_t target, start, end, page, ordinary, edit_target, count, components[8];
    size_t click_target, click_logical, click_after, right, left;
} mark_answer;

static bool mark_answers(litryn_editor_session *session, size_t k, mark_answer *out)
{
    *out = (mark_answer){0};
    litryn_native_inspection *inspection = NULL;
    litryn_native_edit *shown = NULL;
    CHECK(published_edit(session, &inspection, &shown));
    litryn_native_edit_view geometry;
    CHECK(litryn_native_edit_get(shown, &geometry) == LITRYN_OK);
    litryn_native_edit_cell cell = {0};
    bool found = false;
    for (size_t i = 0, nth = k; i < geometry.count && !found; ++i)
    {
        litryn_native_edit_cell before = {.target = SIZE_MAX}, after = {.target = SIZE_MAX};
        CHECK(litryn_native_edit_read_cell(shown, i, &cell) == LITRYN_OK);
        CHECK(!i || litryn_native_edit_read_cell(shown, i - 1, &before) == LITRYN_OK);
        CHECK(i + 1 == geometry.count ||
              litryn_native_edit_read_cell(shown, i + 1, &after) == LITRYN_OK);
        found = cell.target != before.target && cell.target != after.target && !nth--;
    }
    CHECK(found);
    out->target = cell.target;
    out->start = cell.start;
    out->end = cell.start + cell.length;
    out->page = cell.page;
    const litryn_i64 x = cell.left + (cell.right - cell.left) * 3 / 4;
    const litryn_i64 y = cell.top + (cell.bottom - cell.top) / 2;
    size_t scratch[256];
    litryn_inspection_hit hit;
    CHECK(litryn_native_inspection_hit(inspection, geometry.identity, cell.page, x, y,
                                       (litryn_inspection_scratch){scratch, 256}, out->components,
                                       8, &hit) == LITRYN_OK &&
          hit.count <= 8);
    out->ordinary = hit.ordinary;
    out->edit_target = hit.edit_target;
    out->count = hit.count;
    litryn_native_edit_hit at;
    CHECK(litryn_native_edit_frame_point(shown, geometry.identity, hit.edit_target, SIZE_MAX,
                                         cell.page, x, y, &at) == LITRYN_OK &&
          at.outcome == LITRYN_NATIVE_EDIT_CARET);
    out->click_target = at.stop.target;
    out->click_logical = at.stop.logical;
    out->click_after = at.stop.after;
    litryn_live_edit_target from;
    CHECK(stop_target(session, out->start, false, &from));
    CHECK(litryn_native_edit_move(shown, geometry.identity, from.anchor, LITRYN_NATIVE_EDIT_RIGHT,
                                  0, &at) == LITRYN_OK &&
          at.outcome == LITRYN_NATIVE_EDIT_CARET);
    out->right = at.stop.logical;
    CHECK(litryn_native_edit_move(shown, geometry.identity, at.stop.id, LITRYN_NATIVE_EDIT_LEFT, 0,
                                  &at) == LITRYN_OK &&
          at.outcome == LITRYN_NATIVE_EDIT_CARET);
    out->left = at.stop.logical;
    litryn_native_edit_destroy(shown);
    litryn_native_inspection_destroy(inspection);
    return true;
}

/* Lines a letter moves keep their notes' marks (generated text at no source position, taken from
 * the last capture when their lines moved): after a letter before every mark, a letter in a note
 * and a note added and removed, a click on each mark answers as in a cold session of the same
 * bytes and places the caret after it; Right and Left step over it. At every fourth and the last,
 * Backspace at that caret deletes that very note whole, and a letter typed at the text's stop
 * after it lands after the note's call. Without the worker's policy, then reusing, then verifying
 * every page and line it takes. */
static bool notes_after_an_edit(void)
{
    char source[8192];
    size_t n = (size_t)snprintf(source, sizeof(source), "\\paginate(s){");
    for (int p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n,
                              "Para %d has enough words to wrap across several lines of the page, "
                              "and then some more.\\footnote{Note %d.} So that it wraps again.\n\n",
                              p, p);
    }
    n += (size_t)snprintf(source + n, sizeof(source) - n, "End.}\n");
    CHECK(n < sizeof(source));

    static const struct
    {
        const char *from, *to;
    } edits[] = {
        {"Para 0 has", "Para 0 hasz"},
        {"{Note 3.}", "{Note 3z.}"},
        {"Para 1 has", "Para 1\\footnote{Added.} has"},
        {"\\footnote{Added.}", ""},
    };

    for (int mode = 0; mode < 3; ++mode)
    {
        litryn_live_native_policy worker = worker_policy(mode == 2);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
        {
            policy.native = &worker;
        }
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2041, &policy,
                                                      source, n, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        size_t sequence = 1;
        for (size_t e = 0; e < sizeof(edits) / sizeof(*edits); ++e)
        {
            CHECK(replace_in(session, edits[e].from, edits[e].to, sequence++, &report));
            CHECK(equals_cold(session, &report));
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            litryn_editor_session *cold;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2042,
                                                          &policy, bytes, length, NULL, 0, NULL,
                                                          &cold) == LITRYN_OK);
            litryn_live_report cold_report;
            CHECK(litryn_editor_session_prepare(cold, &cold_report) == LITRYN_OK &&
                  cold_report.phase == LITRYN_LIVE_READY);
            const size_t marks = 24 + (e == 2);
            for (size_t k = 0; k < marks; ++k)
            {
                mark_answer warm, fresh;
                CHECK(mark_answers(session, k, &warm) && mark_answers(cold, k, &fresh));
                if (memcmp(&warm, &fresh, sizeof(warm)))
                    fprintf(stderr, "mode %d edit %zu mark %zu: target %zu/%zu caret %zu/%zu\n",
                            mode, e, k, warm.edit_target, fresh.edit_target, warm.click_logical,
                            fresh.click_logical);
                CHECK(!memcmp(&warm, &fresh, sizeof(warm)));
                CHECK(warm.ordinary && !warm.count && warm.edit_target == warm.target &&
                      warm.click_target == warm.target && warm.click_logical == warm.end &&
                      warm.right == warm.end && warm.left == warm.start);
                CHECK(k + 1 < marks || warm.page); /* The last on a later page. */
                if (k % 4 != 1 && k + 1 < marks)
                {
                    continue;
                }
                /* Backspace at the caret the click placed deletes the kth note whole. */
                char before[8192], expected[8192];
                CHECK(length < sizeof(before));
                memcpy(before, bytes, length);
                before[length] = 0;
                const char *note = before;
                for (size_t m = 0; m <= k; ++m)
                {
                    note = strstr(note + (m != 0), "\\footnote{");
                    CHECK(note);
                }
                const char *close = strchr(note, '}');
                CHECK(close);
                (void)snprintf(expected, sizeof(expected), "%.*s%s", (int)(note - before), before,
                               close + 1);
                litryn_live_edit_target caret;
                CHECK(stop_target(session, warm.click_logical, warm.click_after, &caret));
                const litryn_editor_command backspace = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                    .target = caret,
                    .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(session, &backspace, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, expected));
                CHECK(undo_step(session, sequence++, false, &report));
                CHECK(bytes_are(session, before));
                /* A letter typed at the text's own stop after it lands after the note's call. */
                (void)snprintf(expected, sizeof(expected), "%.*sy%s", (int)(close + 1 - before),
                               before, close + 1);
                CHECK(stop_target(session, warm.end, false, &caret));
                const litryn_editor_command letter = {
                    .sequence = sequence++,
                    .revision = litryn_editor_session_state(session).revision,
                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                    .target = caret,
                    .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                    .text = "y",
                    .length = 1};
                CHECK(litryn_editor_session_execute(session, &letter, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(bytes_are(session, expected));
                CHECK(undo_step(session, sequence++, false, &report));
                CHECK(bytes_are(session, before));
                bytes = (const char *)litryn_editor_session_bytes(session, &length);
            }
            litryn_editor_session_destroy(cold);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    printf("PASS notes after an edit: a click on each mark answers as cold and Backspace there "
           "deletes its note, arrows step over it, after a letter, in a note, and a note added "
           "and removed\n");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(wrapper_break_deletion());
    SESSION_CASE(history_leaves_the_caret());
    SESSION_CASE(keys_edit_at_every_stop());
    SESSION_CASE(wrapper_edges_and_emptying());
    SESSION_CASE(kept_style_typing());
    SESSION_CASE(caret_formats());
    SESSION_CASE(formats_left());
    SESSION_CASE(caret_format_allocations());
    SESSION_CASE(link_text_editing());
    SESSION_CASE(text_after_literal_bodies());
    SESSION_CASE(block_wrapper_range_deletion());
    SESSION_CASE(grapheme_across_wrapper());
    SESSION_CASE(grapheme_across_caret_unit());
    SESSION_CASE(styled_span_deletion());
    SESSION_CASE(span_breaks());
    SESSION_CASE(flow_typing_and_seams());
    SESSION_CASE(marks_in_format_scope());
    SESSION_CASE(format_across_paragraphs());
    SESSION_CASE(format_repeated_text());
    SESSION_CASE(format_code());
    SESSION_CASE(paragraph_kinds());
    SESSION_CASE(properties_over_selection());
    SESSION_CASE(notes_after_an_edit());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--wrapper-break"))
    {
        const bool passed = block_wrapper_range_deletion() && grapheme_across_wrapper() &&
                            grapheme_across_caret_unit() && link_text_editing() &&
                            wrapper_break_deletion() && wrapper_edges_and_emptying() &&
                            kept_style_typing() && caret_formats() && styled_span_deletion() &&
                            span_breaks() && flow_typing_and_seams() && marks_in_format_scope();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
