/* The general edit (EDITING "The general edit"): typed edits over selections across headings,
 * blocks, quotes, lists, formatting and comments, written so the source stays well formed, each
 * one transaction equal to a cold session over its bytes, and one Undo step. */
#include "test_editor_session.h"
#include "utf8.h"

/* The native target of the stop at source byte `at`, as Show on Page finds it from the Source
 * view's UTF-16 position: a scalar past U+FFFF is two units, a run of bytes no UTF-8 holds one, as
 * is a line ending of two bytes. */
static bool source_stop(litryn_editor_session *session, size_t at, litryn_live_edit_target *out)
{
    size_t length = 0, unit = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    for (size_t i = 0; i < at && i < length; ++unit)
    {
        const size_t scalar = litryn_utf8_scalar_at(bytes + i, length - i);
        unit += scalar == 4;
        i += scalar ? scalar : litryn_utf8_malformed_at(bytes + i, length - i);
        i += bytes[i - 1] == '\r' && i < length && bytes[i] == '\n';
    }
    litryn_editor_receipt receipt;
    litryn_editor_command q = {
        .revision = litryn_editor_session_state(session).revision, .from = unit, .to = unit};
    if (litryn_editor_session_reveal(session, &q, &receipt) != LITRYN_OK ||
        receipt.status != LITRYN_OK)
    {
        fprintf(stderr, "no stop at byte %zu\n", at);
        return false;
    }
    *out = receipt.reveal;
    return true;
}

typedef enum general_action
{
    GENERAL_DELETE,
    GENERAL_TYPE,
    GENERAL_ENTER,
    GENERAL_BACKSPACE, /* At the caret `[`: the join with the text before. */
    GENERAL_FORWARD,   /* Delete at the caret `[`: the join with the text after. */
} general_action;

typedef struct general_row
{
    /* The source with the selection's ends marked `[` and `]` (a caret: `[` alone). */
    const char *source;
    general_action action;
    const char *text;
    const char *expected;
} general_row;

#define GE_HEAD "\\style(b,leading:16pt)\n\\paginate(s){"
#define GE_FROM "\001"
#define GE_TO "\002"
#define GE_ART "\\artwork(cone){\\ellipse(width: 3mm, height: 3mm, fill: red)}\n"

/* One edit of the selection [from, to) of `source`: it commits as one transaction, its bytes are
 * `expected`, the session equals a cold one over them, and one Undo gives the bytes back. */
static bool general_one(const char *source, size_t length, size_t from, size_t to,
                        general_action action, const char *typed, const char *expected,
                        const char *what, size_t row)
{
    {
        case_line = (int)row;
        litryn_live_policy policy = session_policy();
        litryn_editor_session *session;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2087, &policy,
                                                      source, length, NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target target, end;
        CHECK(source_stop(session, from, &target) && source_stop(session, to, &end));
        target.focus = end.anchor;

        litryn_editor_command c = {
            .sequence = 1,
            .revision = litryn_editor_session_state(session).revision,
            .kind = LITRYN_EDITOR_VISUAL_EDIT,
            .typing = action == GENERAL_TYPE ? 1 : 0,
            .target = target,
            .action = action == GENERAL_ENTER       ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                      : action == GENERAL_BACKSPACE ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                      : action == GENERAL_FORWARD   ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                    : LITRYN_LIVE_EDIT_REPLACE_RANGE,
            .text = action == GENERAL_TYPE ? typed : NULL,
            .length = action == GENERAL_TYPE ? strlen(typed) : 0};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            fprintf(stderr, "%s: row %zu refused (%s, reason %u)\n", what, row,
                    litryn_result_string(receipt.status), receipt.edit_refusal);
            CHECK(false);
        }
        size_t written = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &written);
        if (written != strlen(expected) || memcmp(bytes, expected, written))
        {
            fprintf(stderr, "%s: row %zu wrote %.*s\n", what, row, (int)written,
                    (const char *)bytes);
            CHECK(false);
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(session, &report));
        c = (litryn_editor_command){.sequence = 2,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(session, source));
        litryn_editor_session_destroy(session);
    }
    return true;
}

/* Each row's edit, as general_one. */
static bool general_rows(const general_row *rows, size_t count, const char *what)
{
    for (size_t row = 0; row < count; ++row)
    {
        case_line = (int)row;
        static char source[65536];
        const char *marked = rows[row].source;
        /* Where the source holds brackets of its own, the ends are GE_FROM and GE_TO. */
        const bool marks = strchr(marked, GE_FROM[0]) != NULL;
        const char *open = strchr(marked, marks ? GE_FROM[0] : '[');
        const char *close = strchr(marked, marks ? GE_TO[0] : ']');
        CHECK(open && strlen(marked) < sizeof(source));
        size_t length = 0;
        size_t from = 0, to = 0;
        for (const char *p = marked; *p; ++p)
        {
            if (p == open)
            {
                from = length;
            }
            else if (p == close)
            {
                to = length;
            }
            else
            {
                source[length++] = *p;
            }
        }
        source[length] = 0;
        if (!close)
        {
            to = from;
        }
        CHECK(general_one(source, length, from, to, rows[row].action, rows[row].text,
                          rows[row].expected, what, row));
    }
    return true;
}

/* The maintainer's case and its kin: from inside a heading into the paragraph after it, Delete,
 * Backspace (the same range), typing, Enter; the heading keeps its kind and its closing brace
 * moves after the paragraph's kept end. */
static bool heading_into_paragraph(void)
{
    static const general_row rows[] = {
        {GE_HEAD "\\heading(level: 2){The fi[sh market}\n\nThe ma]rket opens.\n\nNext.}\n",
         GENERAL_DELETE, NULL, GE_HEAD "\\heading(level: 2){The firket opens.}\n\nNext.}\n"},
        {GE_HEAD "\\heading(level: 2){The fi[sh market}\n\nThe ma]rket opens.\n\nNext.}\n",
         GENERAL_TYPE, "x", GE_HEAD "\\heading(level: 2){The fixrket opens.}\n\nNext.}\n"},
        {GE_HEAD "\\heading(level: 2){The fi[sh market}\n\nThe ma]rket opens.\n\nNext.}\n",
         GENERAL_TYPE, "{a}", GE_HEAD "\\heading(level: 2){The fi\\{a\\}rket opens.}\n\nNext.}\n"},
        {GE_HEAD "\\heading(level: 2){The fi[sh market}\n\nThe ma]rket opens.\n\nNext.}\n",
         GENERAL_ENTER, NULL, GE_HEAD "\\heading(level: 2){The fi}\n\nrket opens.\n\nNext.}\n"},
        {GE_HEAD "Lead te[xt.\n\n\\heading{Ti]tle}\n\nNext.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "Lead tetle\n\nNext.}\n"},
        {GE_HEAD "\\heading{[H]}\n\nab}\n", GENERAL_DELETE, NULL, GE_HEAD "\\heading{}\n\nab}\n"},
        {GE_HEAD "\\heading{One [two}\n\n\\heading(level: 2){Three ]four}\n\nNext.}\n",
         GENERAL_DELETE, NULL, GE_HEAD "\\heading{One four}\n\nNext.}\n"},
        {GE_HEAD "\\heading(intro, level: 2){The 1^{s[t} sur]vey}\n\nNext.}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\heading(intro, level: 2){The 1^{s}}\n\n\\heading(level: 2){vey}\n\nNext.}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "heading into paragraph"));
    puts("PASS the general edit from a heading into a paragraph keeps the heading's kind: Delete, "
         "typing, Enter; equal to cold, one Undo step");
    return true;
}

/* The maintainer's case on the bundled Balanced columns example (EDITOR_GUIDE "Selections across
 * headings, blocks and cells"): from inside the heading "The fish market" into the next column's
 * paragraph, Delete, Backspace, Cut (its deletion), typing and Paste give one paragraph of the
 * heading's kind made of the heading's kept start and the paragraph's kept end, and Enter keeps
 * each end's own; each one transaction equal to cold and one Undo step. */
static bool balanced_columns_heading_join(void)
{
    FILE *file = fopen(LITRYN_TEST_ROOT "/examples/column-balance.litryn", "rb");
    CHECK(file);
    static char example[65536];
    const size_t length = fread(example, 1, sizeof(example) - 1, file);
    CHECK(!ferror(file) && length < sizeof(example) - 1);
    fclose(file);
    example[length] = 0;
    const char *heading = strstr(example, "\\heading(level: 2){The fish market}");
    const char *paragraph = strstr(example, "\n\nThe market opens");
    CHECK(heading && paragraph);
    const size_t from = (size_t)(strstr(heading, "fish") - example) + 2;
    const size_t to = (size_t)(paragraph - example) + 2 + 6;
    const size_t end = (size_t)(strstr(example + to, "\n\n") - example);

    static const struct
    {
        general_action action;
        const char *text;
    } edits[] = {{GENERAL_DELETE, NULL},
                 {GENERAL_BACKSPACE, NULL},
                 {GENERAL_TYPE, "x"},
                 {GENERAL_TYPE, "pasted words"},
                 {GENERAL_ENTER, NULL}};

    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        case_line = (int)k;
        static char expected[65536];
        const char *text = edits[k].text ? edits[k].text : "";
        if (edits[k].action == GENERAL_ENTER)
        {
            snprintf(expected, sizeof(expected), "%.*s}\n\n%s", (int)from, example, example + to);
        }
        else
        {
            snprintf(expected, sizeof(expected), "%.*s%s%.*s}%s", (int)from, example, text,
                     (int)(end - to), example + to, example + end);
        }
        CHECK(general_one(example, length, from, to, edits[k].action, edits[k].text, expected,
                          "balanced columns", k));
    }
    puts("PASS on Balanced columns, a selection from the fish market heading into the next "
         "column's paragraph deleted, backspaced, typed and pasted over is one heading of the "
         "heading's start and the paragraph's end, and Enter keeps each end's own; equal to "
         "cold, one Undo step each");
    return true;
}

/* Edits in the text of a body's parts, a comment behind its opening brace, behind each part and
 * before its closing one: the comments stay where they stand. */
static bool beside_comments_between_parts(void)
{
#define GE_NOTED(first, second) \
    GE_HEAD "\\list{ -- a\n\\item{" first "} -- b\n\\item{" second "}--c\n}\n\nEnd.}\n"
#define GE_NOTED_ROWS(first, second) \
    GE_HEAD "\\table{ -- a\n\\row{" first "} -- b\n\\row{" second "}--c\n}\n\nEnd.}\n"
#define GE_NOTED_FIGURE(caption) \
    GE_ART GE_HEAD "\\figure{ -- a\n\\cone(alt: \"Cone\") -- b\n\\caption{" caption "}--c\n}}\n"
    static const general_row rows[] = {
        {GE_NOTED("One[", "Two"), GENERAL_TYPE, "x", GE_NOTED("Onex", "Two")},
        {GE_NOTED("One", "T[w]o"), GENERAL_DELETE, NULL, GE_NOTED("One", "To")},
        {GE_NOTED("On[e", "Two"), GENERAL_ENTER, NULL, GE_NOTED("On}\n\\item{e", "Two")},
        {GE_NOTED("One", "Tw[o"), GENERAL_ENTER, NULL, GE_NOTED("One", "Tw}\n\\item{o")},
        {GE_NOTED_ROWS("a[ | b", "c | d"), GENERAL_TYPE, "x", GE_NOTED_ROWS("ax | b", "c | d")},
        {GE_NOTED_ROWS("a | b", "c | d[d]"), GENERAL_DELETE, NULL, GE_NOTED_ROWS("a | b", "c | d")},
        {GE_NOTED_FIGURE("East [bank."), GENERAL_TYPE, "x", GE_NOTED_FIGURE("East xbank.")},
    };
#undef GE_NOTED
#undef GE_NOTED_ROWS
#undef GE_NOTED_FIGURE
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "beside comments between parts"));
    puts("PASS edits in items, rows and a caption leave the comments beside them where they stand; "
         "equal to cold, one Undo step");
    return true;
}

/* Quotes, blocks and lists: a block the kept end stood in opens again before what it keeps, or
 * goes when it keeps nothing; the kept start's block closes after the joined paragraph. */
static bool blocks_and_lists(void)
{
    static const general_row rows[] = {
        {GE_HEAD "Intro te[xt.\n\n\\quote{Fir]st.\n\nSecond.}\n\nEnd.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "Intro test.\n\n\\quote{Second.}\n\nEnd.}\n"},
        {GE_HEAD "\\quote{One.\n\nTw[o.}\n\nThr]ee.\n\nFour.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "\\quote{One.\n\nTwee.}\n\nFour.}\n"},
        {GE_HEAD "Intro te[xt.\n\n\\block(b){Fir]st.}\n\nEnd.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "Intro test.\n\nEnd.}\n"},
        {GE_HEAD "\\list{\\item{On[e} \\item{Tw]o}}\n\nEnd.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "\\list{\\item{Ono}}\n\nEnd.}\n"},
        {GE_HEAD "\\list{\\item{On[e} \\item{Tw]o} \\item{Three}}\n\nEnd.}\n", GENERAL_TYPE, "x",
         GE_HEAD "\\list{\\item{Onxo} \\item{Three}}\n\nEnd.}\n"},
        {GE_HEAD "\\heading{Ti[tle}\n\n\\quote{Fir]st.\n\nSecond.}}\n", GENERAL_DELETE, NULL,
         GE_HEAD "\\heading{Tist.}\n\n\\quote{Second.}}\n"},
        {GE_HEAD "\\block(b){More.[}\n\\heading{H}}\n", GENERAL_FORWARD, NULL,
         GE_HEAD "\\block(b){More.H}}\n"},
        {GE_HEAD "Intro.\n\n\\quote{[Only.]}\n\nEnd.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "Intro.\n\n\\quote{}\n\nEnd.}\n"},
        /* A caption holds one paragraph: Enter in it ends the figure there, the rest a paragraph
         * after it. */
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The east [bank.}}\n\nNext.}\n",
         GENERAL_ENTER, NULL,
         GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The east }}\n\nbank.\n\nNext.}\n"},
        {GE_ART GE_HEAD
         "\\figure{\\cone(alt: \"Cone\")\\caption{The \\emph{ea[st} bank.}}\n\nNext.}\n",
         GENERAL_ENTER, NULL,
         GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The \\emph{ea}}}\n\n\\emph{st} "
                        "bank.\n\nNext.}\n"},
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The east [bank.}}\n\nNext.}\n",
         GENERAL_TYPE, "\n",
         GE_ART GE_HEAD
         "\\figure{\\cone(alt: \"Cone\")\\caption{The east\\space\\newline()bank.}}\n\nNext.}\n"},
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The ea[st bank.}}\n\nNe]xt.}\n",
         GENERAL_TYPE, "\n",
         GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The ea\\newline()xt.}}}\n"},
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{Bank.[}}\n\nNext.}\n",
         GENERAL_ENTER, NULL,
         GE_ART GE_HEAD
         "\\figure{\\cone(alt: \"Cone\")\\caption{Bank.}}\n\n\\blankline\n\nNext.}\n"},
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The ea[st bank.}}\n\nNe]xt.}\n",
         GENERAL_ENTER, NULL,
         GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{The ea}}\n\nxt.}\n"},
        /* A caption's text deleted whole leaves it empty, its label alone shown. */
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{[The east bank.]}}\n\nNext.}\n",
         GENERAL_DELETE, NULL,
         GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{}}\n\nNext.}\n"},
        {GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{B[}}\n\nNext.}\n",
         GENERAL_BACKSPACE, NULL,
         GE_ART GE_HEAD "\\figure{\\cone(alt: \"Cone\")\\caption{}}\n\nNext.}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "blocks and lists"));
    puts("PASS the general edit across quotes, blocks and list items keeps the earlier one's "
         "kind and reopens or removes the later one, an emptied quote goes, Enter in a caption "
         "ends its figure there and a caption emptied stays; equal to cold, one Undo step");
    return true;
}

/* Backspace and Delete beside an object or a note's mark, and Enter before a mark: the key's
 * reach is the range to the nearest stop, an object or mark going whole, the space before an
 * object going alone, in a note's text as in a story's. */
static bool beside_objects_and_marks(void)
{
    static const general_row rows[] = {
        {GE_ART GE_HEAD "Text green cone [\\cone(alt: \"Green cone\") to port.\n}\n",
         GENERAL_BACKSPACE, NULL,
         GE_ART GE_HEAD "Text green cone\\cone(alt: \"Green cone\") to port.\n}\n"},
        {GE_ART GE_HEAD
         "Text.\\footnote{The\nlaunch green cone [\\cone(alt: \"Green cone\") to port.}\n}\n",
         GENERAL_BACKSPACE, NULL,
         GE_ART GE_HEAD
         "Text.\\footnote{The\nlaunch green cone\\cone(alt: \"Green cone\") to port.}\n}\n"},
        {GE_HEAD "Text.\\footnote{Note.}[ more.\n}\n", GENERAL_BACKSPACE, NULL,
         GE_HEAD "Text. more.\n}\n"},
        {GE_HEAD "\\list{\\item{One[\\footnote{N} two}}\n\nef\n}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\list{\\item{One}\n\\item{\\footnote{N} two}}\n\nef\n}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "beside objects and marks"));
    puts("PASS Backspace beside an object or a note's mark takes the space or the mark whole, and "
         "Enter before a mark splits there; equal to cold, one Undo step");
    return true;
}

/* Inline formatting at either end: the kept start's wrappers close after the typed text, the
 * kept end's open again; one emptied goes, a `\\verb` too, a line ending before a forced break
 * kept; a comment the selection held is kept at the joined paragraph's end. */
static bool formatting_and_comments(void)
{
    static const general_row rows[] = {
        {GE_HEAD "a\\strong{[bc]}\n\\newline()d}\n", GENERAL_DELETE, NULL,
         GE_HEAD "a\n\\newline()d}\n"},
        {GE_HEAD "x a[\\verb{y]}z}\n", GENERAL_DELETE, NULL, GE_HEAD "x az}\n"},
        {GE_HEAD "\\heading{A \\strong{b[c}}\n\nD \\emph{e]f} g.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "\\heading{A \\strong{b}\\emph{f} g.}}\n"},
        {GE_HEAD "\\heading{A [bc}\n\nD \\emph{ef]} g.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "\\heading{A g.}}\n"},
        {GE_HEAD "\\heading{Ti[tle}\n-- kept\n\nPara]graph.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "\\heading{Tigraph.}\n-- kept\n}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "formatting and comments"));
    puts("PASS the general edit closes and reopens formatting at its ends and keeps the comments "
         "it held; equal to cold, one Undo step");
    return true;
}

/* A range from one table cell to another clears the cells it holds and keeps the table (EDITING
 * "Clearing cells"); typing goes into the first cell. */
static bool clearing_cells(void)
{
    static const general_row rows[] = {
        {GE_HEAD "\\table{\n  \\row{Red ca[n | P]ort}\n  \\row{Green | Starboard}\n}\n}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "\\table{\n  \\row{Red ca | ort}\n  \\row{Green | Starboard}\n}\n}\n"},
        {GE_HEAD "\\table{\n  \\row{Red ca[n | Port}\n  \\row{Gre]en | Starboard}\n}\n}\n",
         GENERAL_BACKSPACE, NULL,
         GE_HEAD "\\table{\n  \\row{Red ca | \\cell{}}\n  \\row{en | Starboard}\n}\n}\n"},
        {GE_HEAD "\\table{\n  \\row{Red ca[n | Port}\n  \\row{Gre]en | Starboard}\n}\n}\n",
         GENERAL_TYPE, "a|b",
         GE_HEAD "\\table{\n  \\row{Red caa\\|b | \\cell{}}\n  \\row{en | Starboard}\n}\n}\n"},
        {GE_HEAD "\\table{\n  \\row{\\cell{One [\\strong{two}} | \\cell{\\emph{thr]ee}}}\n}\n}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "\\table{\n  \\row{\\cell{One} | \\cell{\\emph{ee}}}\n}\n}\n"},
        {GE_HEAD "\\table{\n  \\row{Red ca[n | P]ort}\n}\n}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\table{\n  \\row{Red ca\\newline | ort}\n}\n}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "clearing cells"));
    puts("PASS a range across table cells clears their text and keeps the table; typing and "
         "Enter go into the first cell; equal to cold, one Undo step");
    return true;
}

/* Literal text joins as text (EDITING "The general edit"): prose in a literal group is written in
 * braces by the edit that changes it, `\verbatim`'s text a join brings into a paragraph as typing
 * writes it, and `\verbatim` takes a paragraph of text alone, staying apart from one holding
 * anything else, its closer on the line of its own it had. */
static bool literal_joins(void)
{
    static const general_row rows[] = {
        /* A heading written as a literal group which the join brings text into. */
        {GE_HEAD "\\heading[[Literal te" GE_FROM "xt]]\n\nR" GE_TO
                 "un \\verb{tool --help} to list.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "\\heading{Literal teun \\verb{tool --help} to "
                 "list.}}\n"},
        /* `\\verbatim`'s rest joins a paragraph as text: its shared indentation left out, a line
         * ending `\\newline`, a tab `\\tab`, braces escaped. */
        {GE_HEAD "Spaces: \\verb{a  b   " GE_FROM "c}.\n\n\\verbatim{\n    " GE_TO
                 "-- A line.\n  {x}\tend\n}\n\nEnd.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "Spaces: \\verb{a  b   }-- A "
                 "line.\\newline\\{x\\}\\tab()end\n\nEnd.}\n"},
        {GE_HEAD "Spaces: \\verb{a  b   c" GE_FROM "}.\n\n\\verbatim{\n    -" GE_TO
                 "- A line.\n}\n\nEnd.}\n",
         GENERAL_TYPE, "Z", GE_HEAD "Spaces: \\verb{a  b   cZ}- A line.\n\nEnd.}\n"},
        /* A paragraph `\\verbatim` cannot hold (a brace, formatting) stays apart, as Enter
         * leaves it. */
        {GE_HEAD "Code:\n\n\\verbatim{\n  local x\n  en" GE_FROM "d\n}\n\nA" GE_TO
                 " level \\verb[=[t[i]]=] and \\{.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "Code:\n\n\\verbatim{\n  local x\n  en\n}\n\n level "
                 "\\verb[=[t[i]]=] and \\{.}\n"},
        {GE_HEAD "Code:\n\n\\verbatim{\n  lit" GE_FROM "eral\n}\n\nS" GE_TO "ee \\strong{this}.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "Code:\n\n\\verbatim{\n  lit\n}\n\nee "
                 "\\strong{this}.}\n"},
        {GE_HEAD "Code:\n\n\\verbatim{\n  lit" GE_FROM "eral\n}\n\nS" GE_TO "ee \\strong{this}.}\n",
         GENERAL_TYPE, "Q",
         GE_HEAD "Code:\n\n\\verbatim{\n  litQ\n}\n\nee "
                 "\\strong{this}.}\n"},
        {GE_HEAD "Code:\n\n\\verbatim{\n  lit" GE_FROM "eral\n}\n\nS" GE_TO "ee \\strong{this}.}\n",
         GENERAL_ENTER, NULL,
         GE_HEAD "Code:\n\n\\verbatim{\n  lit\n}\n\nee "
                 "\\strong{this}.}\n"},
        /* `\\verbatim` standing in a paragraph, and one written as a literal group. */
        {GE_HEAD "Text to" GE_FROM "o,\n\\verbatim{t" GE_TO
                 "ool report}\nafter which it goes on.}\n",
         GENERAL_DELETE, NULL, GE_HEAD "Text toool report\n\nafter which it goes on.}\n"},
        {GE_HEAD "Own" GE_FROM ".\n\n\\verbatim[=[\n\\" GE_TO "heading{Literal}\n]=]\n\nEnd.}\n",
         GENERAL_DELETE, NULL, GE_HEAD "Ownheading\\{Literal\\}\n\nEnd.}\n"},
        /* Enter: `\\verbatim` opens again with its lines' indentation, and in its literal group. */
        {GE_HEAD "Own.\n\n\\verbatim[=[\n\\heading{Lit" GE_FROM "eral}\n]=]\n\nS" GE_TO "ee.}\n",
         GENERAL_ENTER, NULL,
         GE_HEAD "Own.\n\n\\verbatim[=[\n\\heading{Lit\n]=]\n\nee.}"
                 "\n"},
        {GE_HEAD "Spaces: \\verb{a  b   " GE_FROM "c}.\n\n\\verbatim{\n    " GE_TO
                 "-- A line.\n      x\n}\n\nEnd.}\n",
         GENERAL_ENTER, NULL,
         GE_HEAD "Spaces: \\verb{a  b   }\n\n\\verbatim{\n    -- A "
                 "line.\n      x\n}\n\nEnd.}\n"},
        {GE_HEAD "\\heading[[Literal te" GE_FROM "xt]]\n\nR" GE_TO "un.}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\heading{Literal te}\n\nun.}\n"},
        /* A paragraph of text alone joins `\\verbatim` as its characters. */
        {GE_HEAD "Code:\n\n\\verbatim{\n  local x\n  en" GE_FROM "d\n}\n\nA" GE_TO
                 " level \\verb{t  i} here.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "Code:\n\n\\verbatim{\n  local x\n  en level t  i "
                 "here.\n}}\n"},
        /* A `\\verb` closes as wrappers do, and prose in a literal group opens in braces. */
        {GE_HEAD "A \\verb[=[t[i[j]" GE_FROM "]]=].\n\n\\format(font-size: 10pt)[[" GE_TO
                 "Any {x} here]]\n\nEnd.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "A \\verb[=[t[i[j]]=]\\format(font-size: "
                 "10pt){Any \\{x\\} here}\n\nEnd.}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "literal joins"));
    puts("PASS literal text joins as text; prose in a literal group is written in braces where an "
         "edit changes it; \\verbatim takes text alone and stays apart from anything else");
    return true;
}

/* A `\\verb`'s delimiters follow its text: the part an edit keeps, or what is typed into it, reads
 * back as its bytes. Enter over all of its text breaks the paragraph. */
static bool code_delimiters(void)
{
    static const general_row rows[] = {
        {GE_HEAD "See \\verb[[a" GE_FROM "b" GE_TO "]] now.}\n", GENERAL_TYPE, "]",
         GE_HEAD "See \\verb[=[a]]=] now.}\n"},
        {GE_HEAD "See \\verb[=[a]" GE_FROM "b" GE_TO "]=] now.}\n", GENERAL_TYPE, "=",
         GE_HEAD "See \\verb[==[a]=]==] now.}\n"},
        {GE_HEAD "See \\verb{one {t" GE_FROM "wo} three} n" GE_TO "ow.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "See \\verb[[one {t]]ow.}\n"},
        {GE_HEAD "S" GE_FROM "ee \\verb{one {t" GE_TO "wo} three} now.}\n", GENERAL_ENTER, NULL,
         GE_HEAD "S\n\n\\verb[[wo} three]] now.}\n"},
        {GE_HEAD "See \\verb{one {t" GE_FROM "wo} three} n" GE_TO "ow.}\n", GENERAL_TYPE, "}",
         GE_HEAD "See \\verb{one {t}}ow.}\n"},
        {GE_HEAD "See \\verb[[one ]" GE_FROM "two]] n" GE_TO "ow.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "See \\verb[=[one ]]=]ow.}\n"},
        {GE_HEAD "See \\verb{o" GE_FROM "ne {two}} and \\verb[[th" GE_TO "ree]] now.}\n",
         GENERAL_DELETE, NULL, GE_HEAD "See \\verb{oree} now.}\n"},
        {GE_HEAD "See \\verb{" GE_FROM "one" GE_TO "} now.}\n", GENERAL_ENTER, NULL,
         GE_HEAD "See\\space\n\n\\space()now.}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "code delimiters"));
    puts("PASS a \\verb's delimiters follow the text an edit leaves in it");
    return true;
}

/* A space typed first or last in the place of a selection shows, whatever stands beside it: it is
 * `\\space` at an edge of the text, after another space and beside a `\\newline`. */
static bool typed_spaces(void)
{
    static const general_row rows[] = {
        {GE_HEAD "\\heading{[a}\n\nb] c}\n", GENERAL_TYPE, " x ",
         GE_HEAD "\\heading{\\space()x\\space c}}\n"},
        {GE_HEAD "\\heading{a [b}\n\nc]}\n", GENERAL_TYPE, " x ",
         GE_HEAD "\\heading{a \\space()x\\space}}\n"},
        {GE_HEAD "\\heading{a \\strong{b }[b}\n\n\\strong{c] d}}\n", GENERAL_TYPE, " x ",
         GE_HEAD "\\heading{a \\strong{b }\\space()x\\space\\strong{ d}}}\n"},
        {GE_HEAD "\\list{\\item{[a}\\item{b] c}}}\n", GENERAL_TYPE, " x ",
         GE_HEAD "\\list{\\item{\\space()x\\space c}}}\n"},
        {GE_ART GE_HEAD "a\\newline[\\cone]\\newline()b}\n", GENERAL_TYPE, " x ",
         GE_ART GE_HEAD "a\\newline\\space()x\\space\\newline()b}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "typed spaces"));
    puts("PASS a space typed at either end of what replaces a selection shows there");
    return true;
}

/* A deletion's caret stands where a caret can: beside the one space left of those it brings
 * together, and at the end of a cell's text whose last space goes along. */
static bool caret_beside_spaces(void)
{
    static const general_row rows[] = {
        {GE_HEAD "One " GE_FROM "\\unknown" GE_TO "   two.}\n", GENERAL_DELETE, NULL,
         GE_HEAD "One two.}\n"},
        {GE_HEAD "\\table{\n  \\row{High " GE_FROM "one | 06:12}\n}\n\nT" GE_TO "he end.}\n",
         GENERAL_DELETE, NULL, GE_HEAD "\\table{\n  \\row{High | \\cell{}}\n}\n\nhe end.}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "caret beside spaces"));
    puts("PASS a deletion beside spaces leaves a caret");
    return true;
}

/* A range from a table's cell to text outside the table (EDITING "The general edit"): the cells'
 * text in it is cleared, the text and blocks between go, and no paragraph joins the table. */
static bool cells_to_text(void)
{
    static const general_row rows[] = {
        {GE_HEAD
         "Lead too[.\n\n\\table{\n  \\row{H]igh | 06:12}\n  \\row{Low | 12:30}\n}\n\nEnd.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "Lead too\n\n\\table{\n  \\row{igh | 06:12}\n  "
                 "\\row{Low | 12:30}\n}\n\nEnd.}\n"},
        {GE_HEAD "Lead.\n\n\\table{\n  \\row{High | 06:1[2}\n}\n\nMid.\n\nT]he end.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "Lead.\n\n\\table{\n  \\row{High | 06:1}\n}\n\nhe "
                 "end.}\n"},
        {GE_HEAD "Lead.\n\n\\table{\n  \\row{High | 06:1[2}\n}\n\nMid.\n\nT]he end.}\n",
         GENERAL_TYPE, "x",
         GE_HEAD "Lead.\n\n\\table{\n  \\row{High | 06:1x}\n}\n\nhe "
                 "end.}\n"},
        {GE_HEAD "Lead.\n\n\\table{\n  \\row{High | 06:1[2}\n}\n\nMid.\n\nT]he end.}\n",
         GENERAL_ENTER, NULL,
         GE_HEAD "Lead.\n\n\\table{\n  \\row{High | "
                 "06:1\\newline}\n}\n\nhe end.}\n"},
        {GE_HEAD "\\block(b){Lead[.}\n\n\\table{\n  \\row{H]igh | 06:12}\n}\n\nEnd.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "\\block(b){Lead}\n\n\\table{\n  \\row{igh | "
                 "06:12}\n}\n\nEnd.}\n"},
        {GE_HEAD "\\table{\n  \\row{High | 06:1[2}\n}\n\n\\block(b){A] block.}\n\nEnd.}\n",
         GENERAL_DELETE, NULL,
         GE_HEAD "\\table{\n  \\row{High | 06:1}\n}\n\n\\block(b){block.}\n\nEnd.}\n"},
        {GE_ART GE_HEAD "\\table{\n  \\row{High | lowes[t}\n  \\caption{R]eadings.}\n}\n\nEnd.}\n",
         GENERAL_DELETE, NULL,
         GE_ART GE_HEAD "\\table{\n  \\row{High | lowes}\n  "
                        "\\caption{eadings.}\n}\n\nEnd.}\n"},
        {GE_HEAD "Lead t[oo.\n\n\\table{\n  \\row{High | 06:12}\n}\n\nMid.\n\n\\table{\n  "
                 "\\row{L]ow | 1}\n}\n}\n",
         GENERAL_TYPE, "y", GE_HEAD "Lead ty\n\n\\table{\n  \\row{ow | 1}\n}\n}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "cells to text"));
    puts("PASS a range from a table's cell to text outside the table clears the cells' text in it "
         "and deletes the text between, no paragraph joining the table; equal to cold, one Undo");
    return true;
}

/* An escape is one character on the page, one caret stop: Backspace after it and Delete before it
 * take its whole spelling, never half of it. */
static bool escapes_are_atoms(void)
{
    static const general_row rows[] = {
        {"\\paginate(s){ab\\{[cd\\}ef}\n", GENERAL_BACKSPACE, "", "\\paginate(s){abcd\\}ef}\n"},
        {"\\paginate(s){ab[\\{cd\\}ef}\n", GENERAL_FORWARD, "", "\\paginate(s){abcd\\}ef}\n"},
        {"\\paginate(s){ab\\{cd[\\}ef}\n", GENERAL_FORWARD, "", "\\paginate(s){ab\\{cdef}\n"},
        {"\\paginate(s){ab\\{cd\\}[ef}\n", GENERAL_BACKSPACE, "", "\\paginate(s){ab\\{cdef}\n"},
        {"\\paginate(s){a\\\\[b\\--c}\n", GENERAL_BACKSPACE, "", "\\paginate(s){ab\\--c}\n"},
        {"\\paginate(s){a\\\\b[\\--c}\n", GENERAL_FORWARD, "", "\\paginate(s){a\\\\b-c}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "escapes"));
    puts("PASS an escape is one caret stop: Backspace after it and Delete before it take it whole, "
         "equal to cold, one Undo");
    return true;
}

/* The characters standing for bytes that are no text on the pages of a session's publication, as
 * each page tells them for its marks (litryn_native_inspection_stand_ins), *count: where each one's
 * cell starts in its text, SIZE_MAX where it takes no caret, into the first of `at`. Every region
 * that says so is one of them, and its character's first: its cell, not its glyphs'. */
static bool no_text_marks(litryn_editor_session *session, size_t *at, size_t capacity,
                          size_t *count)
{
    litryn_live_snapshot snap;
    litryn_inspection_view view;
    litryn_inspection_work work;
    litryn_native_edit_view edits;
    CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_inspection_get(snap.inspection, &view, &work) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &edits) == LITRYN_OK);
    *count = 0;
    for (size_t page = 0; page < view.pages; ++page)
    {
        size_t scratch[16], found[16];
        size_t n = 0, visits = 0;
        CHECK(litryn_native_inspection_stand_ins(snap.inspection, view.identity, page,
                                                 (litryn_inspection_scratch){scratch, 16}, found,
                                                 16, &n, &visits) == LITRYN_OK);
        for (size_t k = 0; k < n; ++k, ++*count)
        {
            const litryn_inspection_region r = test_region(snap.inspection, found[k]);
            CHECK(r.page == page && r.stands_in && r.cluster != SIZE_MAX && r.left < r.right &&
                  (!found[k] || test_region(snap.inspection, found[k] - 1).cluster != r.cluster));
            size_t start = SIZE_MAX;
            for (size_t c = 0; c < edits.count; ++c)
            {
                const litryn_native_edit_cell cell = test_cell(snap.interaction, c);
                start = cell.cluster == r.cluster ? cell.start : start;
            }
            if (*count < capacity)
            {
                at[*count] = start;
            }
        }
    }
    CHECK(*count == test_stand_ins(snap.inspection));
    return true;
}

/* A file holding bytes that are not text opens and edits (LANGUAGE "Problems and their
 * stand-ins"): each maximal run, of bytes no UTF-8 holds and control characters alike, stands as
 * one U+FFFD, one caret stop, a problem at its first byte; Backspace after it and Delete before it
 * take its bytes whole; typing beside it and a selection over it edit as any text, every other byte
 * kept exactly. */
static bool runs_of_no_text_are_atoms(void)
{
    static const general_row rows[] = {
        {"\\paginate(s){ab\xff\xfe"
         "[cd}\n",
         GENERAL_BACKSPACE, "", "\\paginate(s){abcd}\n"},
        {"\\paginate(s){ab[\xff\xfe"
         "cd}\n",
         GENERAL_FORWARD, "", "\\paginate(s){abcd}\n"},
        {"\\paginate(s){\\strong{a\xe9[}b}\n", GENERAL_BACKSPACE, "",
         "\\paginate(s){\\strong{a}b}\n"},
        {"\\paginate(s){ab\xe9[cd}\n", GENERAL_TYPE, "X", "\\paginate(s){ab\xe9Xcd}\n"},
        {"\\paginate(s){ab[\xe9"
         "cd}\n",
         GENERAL_TYPE, "X",
         "\\paginate(s){abX\xe9"
         "cd}\n"},
        {"\\paginate(s){a[b\xe9"
         "c]d}\n",
         GENERAL_DELETE, "", "\\paginate(s){ad}\n"},
        {"\\paginate(s){Caf\xe9[ and \\emph{na\xef"
         "ve}}\n",
         GENERAL_BACKSPACE, "",
         "\\paginate(s){Caf and \\emph{na\xef"
         "ve}}\n"},
        {"\\paginate(s){ab\x1b\x7f\xc2\x80[cd}\n", GENERAL_BACKSPACE, "", "\\paginate(s){abcd}\n"},
        {"\\paginate(s){ab[\x0b\xff\x0c"
         "cd}\n",
         GENERAL_FORWARD, "", "\\paginate(s){abcd}\n"},
        {"\\paginate(s){ab\x1b\x7f[cd}\n", GENERAL_TYPE, "X", "\\paginate(s){ab\x1b\x7fXcd}\n"},
        {"\\paginate(s){ab[\x1b\x7f"
         "cd}\n",
         GENERAL_ENTER, "",
         "\\paginate(s){ab\n\n\x1b\x7f"
         "cd}\n"},
        {"\\paginate(s){a[b\x1b"
         "c]d}\n",
         GENERAL_DELETE, "", "\\paginate(s){ad}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "no text"));

    /* Each run is listed once, at its first byte, its range one UTF-16 unit, and marked where it
     * stands. */
    static const char latin[] = "\\paginate(s){Caf\xe9 and \\emph{na\xef"
                                "ve \xff\xfe}}\n";
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2088, &policy, latin,
                                                  strlen(latin), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_editor_problem listed[8];
    const size_t count = litryn_editor_session_problems_from(session, 0, listed, 8);
    CHECK(count == 3);
    static const size_t starts[3] = {16, 30, 34};
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(listed[i].code == 3380 && listed[i].source_start == starts[i] && !listed[i].marked &&
              listed[i].from == starts[i] && listed[i].to == starts[i] + 1);
    }
    size_t marks[4], marked = 0;
    CHECK(no_text_marks(session, marks, 4, &marked) && marked == 3 && marks[0] == 3 &&
          marks[1] == 13 && marks[2] == 19);
    litryn_editor_session_destroy(session);

    /* One in a header is told once and marked on every page that repeats it. */
    static const char repeated[] =
        "\\paginate(s, header: {He\xff"
        "ad}){One.\n\n\\break(page)\n\nTwo.\n\n\\break(page)\n\nThree.}\n";
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2092, &policy,
                                                  repeated, strlen(repeated), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_problems_from(session, 0, listed, 8) == 1 &&
          no_text_marks(session, marks, 4, &marked) && marked == 3);
    litryn_editor_session_destroy(session);

    /* So in a cell's turned text, and a genuine U+FFFD is a character like others. */
    static const char turned[] = "\\paginate(s){\\table{\\row{\\cell(rotation: 90deg){Up\xff"
                                 "ward} | \xef\xbf\xbd}}}\n";
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2091, &policy, turned,
                                                  strlen(turned), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_problems_from(session, 0, listed, 8) == 1 &&
          no_text_marks(session, marks, 4, &marked) && marked == 1);
    litryn_editor_session_destroy(session);

    /* A NUL is such a run: Backspace after it takes it, one Undo gives it back. */
    static const char nul[] = "\\paginate(s){ab\0cd}\n";
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2089, &policy, nul,
                                                  sizeof(nul) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_problems_from(session, 0, listed, 8) == 1 &&
          listed[0].code == 3380 && listed[0].source_start == 15 &&
          no_text_marks(session, marks, 4, &marked) && marked == 1 && marks[0] == 2);
    litryn_live_edit_target target;
    CHECK(source_stop(session, 16, &target));
    litryn_editor_command c = {.sequence = 1,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = target,
                               .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(bytes_are(session, "\\paginate(s){abcd}\n"));
    c = (litryn_editor_command){.sequence = 2,
                                .revision = litryn_editor_session_state(session).revision,
                                .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t written = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &written);
    CHECK(written == sizeof(nul) - 1 && !memcmp(bytes, nul, written));
    litryn_editor_session_destroy(session);
    puts("PASS bytes that are not text open: each run one stop and one problem at its first byte, "
         "Backspace and Delete take it whole, equal to cold, one Undo");
    return true;
}

/* A character that ends a line is one caret stop, as `\\newline` is: typed beside, taken by
 * Backspace and Delete, and typed itself. */
static bool line_ends_are_atoms(void)
{
    static const general_row rows[] = {
        {"\\paginate(s){ab\xe2\x80\xa9[cd}\n", GENERAL_BACKSPACE, "", "\\paginate(s){abcd}\n"},
        {"\\paginate(s){ab[\xc2\x85"
         "cd}\n",
         GENERAL_FORWARD, "", "\\paginate(s){abcd}\n"},
        {"\\paginate(s){ab\xe2\x80\xa8[}\n", GENERAL_TYPE, "X", "\\paginate(s){ab\xe2\x80\xa8X}\n"},
        {"\\paginate(s){ab[\xe2\x80\xa9"
         "cd}\n",
         GENERAL_TYPE, "X",
         "\\paginate(s){abX\xe2\x80\xa9"
         "cd}\n"},
        {"\\paginate(s){ab[cd}\n", GENERAL_TYPE, "\xe2\x80\xa8",
         "\\paginate(s){ab\xe2\x80\xa8"
         "cd}\n"},
    };
    CHECK(general_rows(rows, sizeof(rows) / sizeof(*rows), "line ends"));
    puts("PASS a character that ends a line is one caret stop: Backspace and Delete take it whole, "
         "text is typed beside it, equal to cold, one Undo");
    return true;
}

/* A Source edit of the `units` UTF-16 units before `mark`, found by its bytes, none but ASCII
 * before them: `text` in their place. */
static bool source_edit_before(litryn_editor_session *session, const char *mark, size_t units,
                               size_t bytes_before, const char *text, size_t sequence,
                               litryn_live_report *report)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    const char *found = strstr(bytes, mark);
    CHECK(found);
    const size_t at = (size_t)(found - bytes) - bytes_before;
    const litryn_editor_source_change change = {at, at + units, text, strlen(text)};
    litryn_editor_command edit = {.sequence = sequence,
                                  .revision = litryn_editor_session_state(session).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(session, report) == LITRYN_OK &&
          report->status == LITRYN_OK && report->phase == LITRYN_LIVE_READY);
    return true;
}

/* A character that ends a line and a run of control characters, typed into Source at the start,
 * in the middle and at the end of texts of every kind and deleted again: the text is set each time,
 * equal to cold, the run its one problem and marked where it stands, not where the contents repeat
 * a heading's words, and the bytes are back as they were. */
static bool typed_line_ends_and_controls(void)
{
    static const char source[] =
        "\\paginate(s){\\contents()\n\n\\heading{Head line}\n\nPlain words.\n\n"
        "\\list{\\item{Item words}}\n\n\\table{\\row{Cell words | two}}\n\n"
        "A \\strong{bold words}\\footnote{Note words} end.}\n";
    static const char *const places[] = {"Head line", " line}",     "}\n\nPlain",  "Plain",
                                         " words.\n", "\n\n\\list", "em words",    "Cell words",
                                         " | two",    "ld words}",  "}\\footnote", "te words"};

    static const struct
    {
        const char *typed;
        size_t units, problems;
    } cases[] = {{"\xc2\x85", 1, 0},
                 {"\xe2\x80\xa8", 1, 0},
                 {"\xe2\x80\xa9\xe2\x80\xa9", 2, 0},
                 {"\x7f", 1, 1},
                 {"\x01\x0b\xc2\x80", 3, 1}};

    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2090, &policy, source,
                                                  strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    size_t sequence = 0;
    for (size_t place = 0; place < sizeof(places) / sizeof(*places); ++place)
    {
        for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
        {
            case_line = (int)(100 * place + i);
            litryn_editor_problem listed[4];
            CHECK(source_edit_before(session, places[place], 0, 0, cases[i].typed, ++sequence,
                                     &report) &&
                  equals_cold(session, &report));
            size_t marks[4], marked = 0;
            CHECK(litryn_editor_session_problems_from(session, 0, listed, 4) == cases[i].problems &&
                  (!cases[i].problems || listed[0].code == 3380) &&
                  no_text_marks(session, marks, 4, &marked) && marked == cases[i].problems);
            CHECK(source_edit_before(session, places[place], cases[i].units, strlen(cases[i].typed),
                                     "", ++sequence, &report) &&
                  equals_cold(session, &report) && bytes_are(session, source));
        }
    }
    litryn_editor_session_destroy(session);
    puts("PASS characters that end a line and controls, typed and deleted in texts of every kind: "
         "set each time, equal to cold, a run of controls one problem");
    return true;
}

/* What Enter writes and a join takes in a document of each kind of line ending: what it does in one
 * of line feeds, in the document's own. */
static bool line_endings_kept(void)
{
    static const general_row rows[] = {
        {GE_HEAD "One t[wo.}\n", GENERAL_ENTER, NULL, GE_HEAD "One t\n\nwo.}\n"},
        {GE_HEAD "One.[\n\nTwo.}\n", GENERAL_ENTER, NULL, GE_HEAD "One.\n\n\\blankline\n\nTwo.}\n"},
        {GE_HEAD "one\n  [two}\n", GENERAL_ENTER, NULL, GE_HEAD "one\n\n\n  two}\n"},
        {GE_HEAD "\\block{\n  O[ne\n}}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\block{\n  O\n\n  ne\n}}\n"},
        {GE_HEAD "\\heading{\n  O[ne\n}}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\heading{\n  O\n}\n\n\\heading{\n  ne\n}}\n"},
        {GE_HEAD "\\list{\n  \\item{O[ne}\n}}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\list{\n  \\item{O}\n  \\item{ne}\n}}\n"},
        {GE_HEAD "\\list{\n  \\item{One}\n  \\item{[}\n}}\n", GENERAL_ENTER, NULL,
         GE_HEAD "\\list{\n  \\item{One}\n}\n\n\\blankline}\n"},
        {GE_HEAD "One [two.\n\n-- note\nThr]ee.}\n", GENERAL_ENTER, NULL,
         GE_HEAD "One\\space\n-- note\n\nee.}\n"},
        {GE_HEAD "one\n\n\n  [two}\n", GENERAL_BACKSPACE, NULL, GE_HEAD "one\n  two}\n"},
        {GE_HEAD "\\block{\n  one\n\n  [two\n}}\n", GENERAL_BACKSPACE, NULL,
         GE_HEAD "\\block{\n  onetwo\n}}\n"},
        {GE_HEAD "\\block{\n  one\n\n  -- note\n  [two\n}}\n", GENERAL_BACKSPACE, NULL,
         GE_HEAD "\\block{\n  one\n  -- note\n  two\n}}\n"},
        {GE_HEAD "\\heading{\n  one[\n}\n\n\\heading{\n  two\n}}\n", GENERAL_FORWARD, NULL,
         GE_HEAD "\\heading{\n  onetwo\n}}\n"},
        {GE_HEAD "one[\n\n\\blankline\n\ntwo}\n", GENERAL_FORWARD, NULL, GE_HEAD "one\n\ntwo}\n"},
    };

    static const struct
    {
        const char *bytes, *what;
    } endings[] = {{"\n", "line feeds"}, {"\r\n", "CRLF"}, {"\r", "carriage returns"}};

    for (size_t k = 0; k < sizeof(endings) / sizeof(*endings); ++k)
    {
        general_row own[sizeof(rows) / sizeof(*rows)];
        static char text[sizeof(rows) / sizeof(*rows)][2][256];
        for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
        {
            const char *const read[] = {rows[row].source, rows[row].expected};
            for (size_t side = 0; side < 2; ++side)
            {
                size_t length = 0;
                for (const char *c = read[side]; *c; ++c)
                {
                    const char *const written = *c == '\n' ? endings[k].bytes : c;
                    const size_t taken = *c == '\n' ? strlen(written) : 1;
                    CHECK(length + taken < sizeof(text[row][side]));
                    memcpy(text[row][side] + length, written, taken);
                    length += taken;
                }
                text[row][side][length] = 0;
            }
            own[row] = rows[row];
            own[row].source = text[row][0];
            own[row].expected = text[row][1];
        }
        CHECK(general_rows(own, sizeof(rows) / sizeof(*rows), endings[k].what));
    }
    puts(
        "PASS Enter and the joins write and take the document's own line endings, line feeds, CRLF "
        "or carriage returns; equal to cold, one Undo step");
    return true;
}

/* A paragraph layout fails at stands as marks (LANGUAGE "Problems and their stand-ins", 3443): no
 * key, at any stop its source or the text beside it has, changes a byte of it. */
static bool marks_take_no_key(void)
{
#define MARKED "Walrus \\emph{and} \\(x\\) text."
#define EQUATION "\\equation(sum){x = y}"
    static const char source[] =
        "\\paginate(s){First.\n\n" MARKED "\n\nBetween.\n\n" EQUATION "\n\nLast.}\n";
    static const char *const marked[] = {MARKED, EQUATION};
    static const char *const texts[] = {"Walrus", NULL};
    static const litryn_text_layout_fault fault = {LITRYN_TEXT_LAYOUT_BREAK, texts};
    static const litryn_live_edit_action actions[] = {
        LITRYN_LIVE_EDIT_DELETE_BACKWARD, LITRYN_LIVE_EDIT_DELETE_FORWARD,
        LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_LIVE_EDIT_REPLACE_RANGE};
    litryn_live_native_policy native = session_native;
    native.fault = &fault;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 2088, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    const size_t from = (size_t)(strstr(source, "First") - source);
    const size_t to = (size_t)(strstr(source, "}\n") - source);
    size_t taken = 0, inside = 0;
    litryn_u64 sequence = 0;
    for (size_t n = 0; n < (to - from + 1) * sizeof(actions) / sizeof(*actions); ++n)
    {
        const size_t at = from + n / (sizeof(actions) / sizeof(*actions));
        const litryn_live_edit_action action = actions[n % (sizeof(actions) / sizeof(*actions))];
        const bool typed = action == LITRYN_LIVE_EDIT_REPLACE_RANGE;
        const litryn_u64 revision = litryn_editor_session_state(session).revision;
        litryn_editor_command c = {.revision = revision, .from = at, .to = at};
        litryn_editor_receipt receipt;
        if (litryn_editor_session_reveal(session, &c, &receipt) != LITRYN_OK ||
            receipt.status != LITRYN_OK)
        {
            inside += !typed;
            continue;
        }
        c = (litryn_editor_command){.sequence = ++sequence,
                                    .revision = revision,
                                    .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                    .typing = typed,
                                    .target = receipt.reveal,
                                    .action = action,
                                    .text = typed ? "Z" : NULL,
                                    .length = typed};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            continue;
        }
        ++taken;
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
        size_t whole = 0;
        for (size_t k = 0; k < 2; ++k)
        {
            const size_t held = strlen(marked[k]);
            for (size_t i = 0; i + held <= length; ++i)
                whole += !memcmp(bytes + i, marked[k], held);
        }
        if (whole != 2)
            fprintf(stderr, "action %d at byte %zu wrote %.*s\n", (int)action, at, (int)length,
                    (const char *)bytes);
        CHECK(whole == 2);
        c = (litryn_editor_command){.sequence = ++sequence,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && bytes_are(session, source));
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
    }
    printf("marked text: %zu keys taken beside it, %zu places and keys without a stop\n", taken,
           inside);
    CHECK(taken > 20 && inside);
    litryn_editor_session_destroy(session);
#undef MARKED
#undef EQUATION
    puts("PASS text standing as marks: no key at any stop in it or beside it changes it");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(heading_into_paragraph());
    SESSION_CASE(balanced_columns_heading_join());
    SESSION_CASE(blocks_and_lists());
    SESSION_CASE(beside_comments_between_parts());
    SESSION_CASE(formatting_and_comments());
    SESSION_CASE(beside_objects_and_marks());
    SESSION_CASE(clearing_cells());
    SESSION_CASE(literal_joins());
    SESSION_CASE(code_delimiters());
    SESSION_CASE(typed_spaces());
    SESSION_CASE(caret_beside_spaces());
    SESSION_CASE(cells_to_text());
    SESSION_CASE(escapes_are_atoms());
    SESSION_CASE(runs_of_no_text_are_atoms());
    SESSION_CASE(line_ends_are_atoms());
    SESSION_CASE(typed_line_ends_and_controls());
    SESSION_CASE(line_endings_kept());
    SESSION_CASE(marks_take_no_key());
    return passed;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    session_keeps();
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
