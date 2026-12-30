/* The text a caret stands in (EDITING "Ranges across targets"): the words of one text, of one note
 * in it or of one argument. Its keys pass what is set between its lines, and what is selected in it
 * and changed leaves the others as they were. */
#include "native_edit.h"
#include "test_editor_session.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const char head[] = "\\style(basic, font-family: \"Tinos\")\n"
                           "\\command(said, takes: inline){return doc.forward(body)}\n"
                           "\\document(style: basic)\n\\paginate(t){";
static const char tail[] = "}\n";

typedef struct document
{
    test_allocator_state memory;
    litryn_editor_session *session;
    litryn_u64 sequence;
    size_t caret; /* The byte the text's `~` stood before. */
} document;

static bool execute(document *d, litryn_editor_command c, litryn_editor_receipt *receipt)
{
    c.sequence = ++d->sequence;
    c.revision = litryn_editor_session_state(d->session).revision;
    CHECK(litryn_editor_session_execute(d->session, &c, receipt) == LITRYN_OK);
    return true;
}

/* A document of one text, its calls of \said run. */
static bool document_open(document *d, const char *text)
{
    char source[1024];
    const char *const mark = strchr(text, '~');
    const size_t before = mark ? (size_t)(mark - text) : 0;
    const int length = snprintf(source, sizeof(source), "%s%.*s%s%s", head, (int)before, text,
                                text + before + (mark != NULL), tail);
    CHECK(length > 0 && (size_t)length < sizeof(source));
    *d = (document){.caret = sizeof(head) - 1 + before};
    const litryn_live_policy policy = session_policy();
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&d->memory), 2397, &policy,
                                                  source, (size_t)length, NULL, 0, NULL,
                                                  &d->session) == LITRYN_OK &&
          execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_TRUST}, &receipt) &&
          receipt.status == LITRYN_OK && ready(d->session));
    return true;
}

static bool document_close(document *d)
{
    litryn_editor_session_destroy(d->session);
    CHECK(!d->memory.live_count && !d->memory.metadata_error);
    return true;
}

static const litryn_native_edit *caret_index(document *d, litryn_inspection_identity *id)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view view;
    CHECK(litryn_editor_session_snapshot(d->session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
    *id = view.identity;
    return snap.interaction;
}

/* The brace that opens the words byte `at` stands among, of a note or an argument; 0 where they
 * are the text's own. */
static size_t opened_by(const unsigned char *bytes, size_t at)
{
    static const char *const calls[] = {"\\footnote", "\\endnote", "\\said"};
    size_t closed = 0;
    while (at--)
    {
        closed += bytes[at] == '}';
        if (bytes[at] != '{' || closed)
        {
            closed -= bytes[at] == '{';
            continue;
        }
        for (size_t i = 0; i < COUNT(calls); ++i)
        {
            const size_t length = strlen(calls[i]);
            if (at >= length && !memcmp(bytes + at - length, calls[i], length))
            {
                return at;
            }
        }
    }
    return 0;
}

/* A place a caret stands at in the source: before a capital, which only text holds, in an empty
 * line and in an empty note. */
typedef struct place
{
    size_t text, group; /* opened_by's, and the index's. */
    litryn_native_edit_stop stop;
} place;

static bool is_place(const unsigned char *bytes, size_t at)
{
    static const char blank[] = "\\blankline";
    return (bytes[at] >= 'A' && bytes[at] <= 'Z') || !memcmp(bytes + at, "{}", 2) ||
           !strncmp((const char *)bytes + at, blank, sizeof(blank) - 1);
}

static size_t places_of(document *d, place *out, size_t room)
{
    litryn_inspection_identity id;
    CHECK(ready(d->session));
    const litryn_native_edit *const index = caret_index(d, &id);
    size_t length;
    const unsigned char *const bytes = litryn_editor_session_bytes(d->session, &length);
    size_t count = 0;
    for (size_t at = sizeof(head) - 1; at + 1 < length; ++at)
    {
        litryn_live_edit_target target;
        if (!is_place(bytes, at))
        {
            continue;
        }
        const size_t inside = at + (bytes[at] == '{');
        CHECK(count < room && byte_stop(d->session, inside, &target) &&
              litryn_native_edit_stop_get(index, id, target.anchor, &out[count].stop) == LITRYN_OK);
        out[count].text = opened_by(bytes, inside);
        out[count].group = test_cell(index, target.anchor / 2).navigation_group;
        ++count;
    }
    return count;
}

/* The texts of these tests. `columns`: some lines of one stand beside one another. */
static const struct
{
    const char *text;
    bool columns;
} texts[] = {
    {"AB\\footnote{CD} EF\\footnote{GH} IJ.\n\nKL\\footnote{MN\n\nOP}\n\n\\break(page)\n\n"
     "QR\\footnote{ST}",
     false},
    {"AB\\endnote{CD} EF\\endnote{GH\n\nIJ}\n\n\\endnotes\n\nKL", false},
    {"AB\n\n\\blankline\n\nCD\\footnote{EF\n\n\\blankline\n\nGH} IJ\\footnote{} KL", false},
    {"AB \\said{CD\\footnote{EF}\\newline()GH\\newline()IJ} KL\\footnote{MN}\n\nOP", false},
    {"\\heading{AB\\footnote{CD}}\n\n\\list{\n  \\item{EF\\footnote{GH}}\n}\n\n"
     "\\table{\n  \\row{\\cell{IJ\\footnote{KL}} | \\cell{MN}}\n}",
     true},
};

/* Each text has a group to itself, and does after a letter typed in the first and after a note put
 * in before the others. */
static bool each_text_is_a_group(void)
{
    static const litryn_editor_source_change note = {
        .from = sizeof(head), .to = sizeof(head), .text = "\\footnote{WX}", .length = 13};
    size_t count = 0;
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        document d;
        CHECK(document_open(&d, texts[i].text));
        for (unsigned edit = 0; edit < 3; ++edit)
        {
            place at[64];
            litryn_editor_receipt receipt;
            if (edit == 1)
            {
                litryn_live_edit_target first;
                const size_t from = strcspn(texts[i].text, "A") + sizeof(head) - 1;
                CHECK(byte_stop(d.session, from, &first) &&
                      execute(&d,
                              (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                      .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                                      .target = first,
                                                      .text = "Z",
                                                      .length = 1},
                              &receipt) &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            else if (edit == 2 && i != COUNT(texts) - 1)
            {
                CHECK(execute(&d,
                              (litryn_editor_command){
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &note, .count = 1},
                              &receipt) &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            const size_t places = places_of(&d, at, COUNT(at));
            for (size_t a = 0; a < places; ++a)
            {
                for (size_t b = 0; b < places; ++b)
                {
                    if ((at[a].text == at[b].text) != (at[a].group == at[b].group))
                    {
                        fprintf(stderr,
                                "text %zu, edit %u: places %zu and %zu, groups %zu and %zu\n", i,
                                edit, a, b, at[a].group, at[b].group);
                        return false;
                    }
                }
            }
            count += places;
        }
        CHECK(document_close(&d));
    }
    printf("PASS %zu places of texts, notes and arguments stand in groups of their own\n", count);
    return true;
}

/* The arrows from a text's one end to its other: each keeps to the text, across passes every place
 * and up and down each line once, whatever is set between them. */
static bool arrows_pass_the_rest(void)
{
    size_t steps = 0;
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        document d;
        place at[64];
        litryn_inspection_identity id;
        CHECK(document_open(&d, texts[i].text));
        const size_t places = places_of(&d, at, COUNT(at));
        const litryn_native_edit *const index = caret_index(&d, &id);
        for (size_t first = 0; first < places; ++first)
        {
            /* The places of one text, taken up at its first. */
            size_t own[64];
            size_t count = 0;
            for (size_t k = 0; k < places; ++k)
            {
                if (at[k].text == at[first].text)
                {
                    own[count++] = k;
                }
            }
            if (own[0] != first)
            {
                continue;
            }
            for (unsigned direction = 0; direction < 4; ++direction)
            {
                const bool down = direction >= LITRYN_NATIVE_EDIT_UP;
                const bool next =
                    direction == LITRYN_NATIVE_EDIT_RIGHT || direction == LITRYN_NATIVE_EDIT_DOWN;
                if (down && texts[i].columns)
                {
                    continue;
                }
                litryn_native_edit_hit h;
                CHECK(litryn_native_edit_text_edge(index, id, at[first].stop.id, !next, &h) ==
                          LITRYN_OK &&
                      h.outcome == LITRYN_NATIVE_EDIT_CARET);
                size_t passed = 0;
                while (h.outcome == LITRYN_NATIVE_EDIT_CARET)
                {
                    const litryn_native_edit_stop now = h.stop;
                    const litryn_native_edit_stop *want = NULL;
                    CHECK(test_cell(index, now.id / 2).navigation_group == at[first].group);
                    /* What is passed is the next place, or the next line's first one. */
                    while (passed < count)
                    {
                        want = &at[own[next ? passed : count - 1 - passed]].stop;
                        if (down ? want->line != now.line : want->logical != now.logical)
                        {
                            break;
                        }
                        ++passed;
                    }
                    ++steps;
                    CHECK(steps < 100000 &&
                          litryn_native_edit_move(index, id, now.id,
                                                  (litryn_native_edit_direction)direction, now.x,
                                                  &h) == LITRYN_OK);
                }
                if (passed != count)
                {
                    fprintf(stderr,
                            "text %zu from its place %zu, direction %u: %zu of %zu places\n", i,
                            first, direction, passed, count);
                    return false;
                }
            }
        }
        CHECK(document_close(&d));
    }
    printf("PASS %zu steps of the arrows keep to a text and pass what is set between its lines\n",
           steps);
    return true;
}

/* A paragraph taken whole holds its own text's words alone, and Ctrl+Down from the text's first
 * place and Ctrl+Up from its last stop at the first of them in each, whatever words begin it. */
static bool paragraphs_are_their_texts(void)
{
    static const char text[] = "AB\n\n\\said{CD}EF\n\nGH \\said{IJ}\n\n\\blankline\n\n"
                               "KL \\said{MN} OP\\footnote{\\said{QR}ST\n\nUV} WX\n\n"
                               "\\said{YZ}\n\nAB CD";
    size_t steps = 0;
    document d;
    place at[64];
    bool begins[64];
    litryn_inspection_identity id;
    CHECK(document_open(&d, text));
    const size_t places = places_of(&d, at, COUNT(at));
    const litryn_native_edit *const index = caret_index(&d, &id);
    for (size_t k = 0; k < places; ++k)
    {
        litryn_native_edit_hit ends[2];
        CHECK(litryn_native_edit_unit_range(index, id, at[k].stop.id,
                                            LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH, &ends[0],
                                            &ends[1]) == LITRYN_OK);
        const bool empty = ends[0].outcome != LITRYN_NATIVE_EDIT_CARET;
        begins[k] = empty || ends[0].stop.logical == at[k].stop.logical;
        CHECK(empty || (litryn_native_edit_same_text(index, ends[0].stop.id, at[k].stop.id) &&
                        litryn_native_edit_same_text(index, ends[1].stop.id, at[k].stop.id)));
    }
    for (size_t from = 0; from < places; ++from)
    {
        size_t others[2] = {0, 0}; /* Of its text's places, those after it and before it. */
        for (size_t k = 0; k < places; ++k)
        {
            others[k < from] += k != from && at[k].text == at[from].text;
        }
        for (unsigned down = 0; down < 2; ++down)
        {
            litryn_native_edit_hit h = {.stop = at[from].stop};
            for (size_t n = 1; !others[down] && n < places; ++n)
            {
                const size_t k = down ? from + n : from - n;
                if (k >= places || at[k].text != at[from].text || !begins[k])
                {
                    continue;
                }
                CHECK(litryn_native_edit_paragraph_step(index, id, h.stop.id, down != 0, &h) ==
                          LITRYN_OK &&
                      h.outcome == LITRYN_NATIVE_EDIT_CARET &&
                      h.stop.logical == at[k].stop.logical);
                ++steps;
            }
        }
    }
    CHECK(document_close(&d));
    printf("PASS %zu steps by paragraphs stop at each of a text's own\n", steps);
    return true;
}

/* The text the case writes without the caret's mark. */
static bool holds(document *d, const char *text)
{
    char want[1024];
    size_t length;
    size_t count = 0;
    const unsigned char *const bytes = litryn_editor_session_bytes(d->session, &length);
    for (; *text; ++text)
    {
        want[count] = *text;
        count += *text != '~';
    }
    const size_t inner = length - (sizeof(head) - 1) - (sizeof(tail) - 1);
    if (inner == count && !memcmp(bytes + sizeof(head) - 1, want, count))
    {
        return true;
    }
    fprintf(stderr, "got  %.*s\nwant %.*s\n", (int)inner, (const char *)bytes + sizeof(head) - 1,
            (int)count, want);
    return false;
}

/* What Ctrl+A selects with the caret where `at` stands. */
static bool whole_text(document *d, litryn_live_edit_target at, litryn_live_edit_target *out)
{
    litryn_inspection_identity id;
    litryn_native_edit_hit ends[2];
    const litryn_native_edit *const index = caret_index(d, &id);
    for (size_t end = 0; end < 2; ++end)
    {
        CHECK(litryn_native_edit_text_edge(index, id, at.anchor, end != 0, &ends[end]) ==
                  LITRYN_OK &&
              ends[end].outcome == LITRYN_NATIVE_EDIT_CARET);
    }
    return target_of(d->session, ends[0].stop.id, ends[1].stop.id, out);
}

static litryn_editor_command written(litryn_live_edit_target at, const char *text)
{
    return (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .target = at,
                                   .text = text,
                                   .length = text ? strlen(text) : 0};
}

static litryn_editor_command strong(litryn_live_edit_target at, bool on)
{
    return (litryn_editor_command){.kind = LITRYN_EDITOR_SET_FORMAT,
                                   .target = at,
                                   .format_visual = true,
                                   .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                   .wrapper_state = on ? LITRYN_AUTHORED_EDIT_WRAPPER_ON
                                                       : LITRYN_AUTHORED_EDIT_WRAPPER_OFF};
}

/* `c` writes `after` in place of `before`; one Undo and one Redo give the one and the other. */
static bool changes(document *d, litryn_editor_command c, const char *before, const char *after)
{
    litryn_editor_receipt receipt;
    CHECK(execute(d, c, &receipt) && receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(holds(d, after));
    for (unsigned redo = 0; redo < 2; ++redo)
    {
        const litryn_editor_command step = {.kind = redo ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
        CHECK(execute(d, step, &receipt) && receipt.status == LITRYN_OK &&
              holds(d, redo ? after : before));
    }
    return true;
}

/* All of the text the caret stands in, typed over, deleted and made strong, changes nothing else:
 * its own notes go with their marks. A letter typed where the caret is left is in that text, and
 * what was made strong is selected still. */
static bool whole_text_changes(void)
{
    static const struct
    {
        const char *text; /* `~` where the caret stands. */
        const char *typed, *deleted;
        const char
            *then; /* A letter typed at the caret that is left, NULL for none in an argument. */
        const char *strong;
    } cases[] = {
        {"\nFirst~.\\footnote{One note.} More.\\footnote{Another.}\n\nSecond.\n", "\nN\n", "",
         "\nN\n",
         "\n\\strong{First.\\footnote{One note.} More.\\footnote{Another.}}\n\n"
         "\\strong{Second.}\n"},
        {"First.\\footnote{One~ note.} More.\\footnote{Another.}\n\nSecond.",
         "First.\\footnote{N} More.\\footnote{Another.}\n\nSecond.",
         "First.\\footnote{} More.\\footnote{Another.}\n\nSecond.",
         "First.\\footnote{N} More.\\footnote{Another.}\n\nSecond.",
         "First.\\footnote{\\strong{One note.}} More.\\footnote{Another.}\n\nSecond."},
        {"First.\\footnote{One note.} More.\\footnote{Another~.\n\nIts second.}\n\nSecond.",
         "First.\\footnote{One note.} More.\\footnote{N}\n\nSecond.",
         "First.\\footnote{One note.} More.\\footnote{}\n\nSecond.",
         "First.\\footnote{One note.} More.\\footnote{N}\n\nSecond.",
         "First.\\footnote{One note.} More.\\footnote{\\strong{Another.}\n\n"
         "\\strong{Its second.}}\n\nSecond."},
        {"First~.\\endnote{One note.} More.\\endnote{Another.}\n\n\\endnotes\n\nLast.", "N", "",
         "\nN\n",
         "\\strong{First.\\endnote{One note.} More.\\endnote{Another.}}\n\n\\endnotes\n\n"
         "\\strong{Last.}"},
        {"First.\\endnote{One~ note.} More.\\endnote{Another.}\n\n\\endnotes\n\nLast.",
         "First.\\endnote{N} More.\\endnote{Another.}\n\n\\endnotes\n\nLast.",
         "First.\\endnote{} More.\\endnote{Another.}\n\n\\endnotes\n\nLast.",
         "First.\\endnote{N} More.\\endnote{Another.}\n\n\\endnotes\n\nLast.",
         "First.\\endnote{\\strong{One note.}} More.\\endnote{Another.}\n\n\\endnotes\n\nLast."},
        {"First~.\\endnote{One note.} More.\n\n\\endnotes", "N\n\n\\endnotes",
         "\\blankline\n\n\\endnotes", "N\n\n\\endnotes",
         "\\strong{First.\\endnote{One note.} More.}\n\n\\endnotes"},
        {"First. \\said{One~ word\\footnote{A note.}} more.", "First. \\said{N} more.",
         "First. \\said{} more.", NULL,
         "First. \\said{\\strong{One word\\footnote{A note.}}} more."},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (unsigned change = 0; change < 3; ++change)
        {
            document d;
            litryn_live_edit_target at;
            litryn_live_edit_target all;
            const char *const text = cases[i].text;
            CHECK(document_open(&d, text) && byte_stop(d.session, d.caret, &at) &&
                  whole_text(&d, at, &all));
            if (change == 0)
            {
                CHECK(changes(&d, written(all, "N"), text, cases[i].typed));
            }
            else if (change == 1)
            {
                CHECK(changes(&d, written(all, ""), text, cases[i].deleted));
                CHECK(!cases[i].then ||
                      (settled_selection(d.session, &at) && at.anchor == at.focus &&
                       changes(&d, written(at, "N"), cases[i].deleted, cases[i].then)));
            }
            else
            {
                CHECK(changes(&d, strong(all, true), text, cases[i].strong) &&
                      settled_selection(d.session, &at) && whole_text(&d, at, &all) &&
                      at.anchor == all.anchor && at.focus == all.focus &&
                      changes(&d, strong(at, false), cases[i].strong, text));
            }
            CHECK(document_close(&d));
        }
    }
    printf("PASS %zu texts and notes changed whole leave the others as they were\n", COUNT(cases));
    return true;
}

/* What is asked of a selection between two texts, which no page makes
 * (litryn_native_pointer_focus), is refused and changes nothing. */
static bool two_texts_are_refused(void)
{
    static const char text[] = "AB\\footnote{CD} EF \\said{GH}\\footnote{IJ}\n\nKL\\endnote{MN}\n\n"
                               "\\endnotes";
    size_t refused = 0;
    document d;
    place at[64];
    CHECK(document_open(&d, text));
    const size_t places = places_of(&d, at, COUNT(at));
    const litryn_u64 revision = litryn_editor_session_state(d.session).revision;
    for (size_t pair = 0; pair < places * places; ++pair)
    {
        const place *const from = &at[pair / places];
        const place *const to = &at[pair % places];
        if (from->text == to->text)
        {
            continue;
        }
        litryn_live_edit_target both;
        CHECK(target_of(d.session, from->stop.id, to->stop.id, &both));
        litryn_editor_command asked[] = {written(both, "N"), written(both, ""), written(both, NULL),
                                         strong(both, true)};
        asked[2].action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
        for (size_t i = 0; i < COUNT(asked); ++i, ++refused)
        {
            litryn_editor_receipt receipt;
            CHECK(execute(&d, asked[i], &receipt) &&
                  receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.update.committed &&
                  litryn_editor_session_state(d.session).revision == revision && holds(&d, text));
        }
    }
    CHECK(document_close(&d));
    printf("PASS %zu changes of a selection between two texts are refused\n", refused);
    return true;
}

/* A mark or a reference whose number starts or ends in a space the text's own beside it joins is
 * one place for the caret as any other is: its ends are its command's, in a line, at a line's end
 * and at its paragraph's edges, and what is typed after it stands behind the command. */
static bool labels_end_at_their_commands(void)
{
    static const char *const formats[] = {"{n}. ", " {n}", " {n:I} ", "{n}"};
    static const char *const beside[][2] = {{"AX", " BE"}, {"AX ", "BE"}, {"AX ", " BE"},
                                            {"AX", "BE"},  {"", " BE"},   {"AX", ""}};
    static const size_t words[] = {2, 28, 30, 32, 34, 36, 38};
    size_t count = 0;
    size_t ending = 0;
    for (size_t i = 0; i < 2 * COUNT(formats) * COUNT(beside) * COUNT(words); ++i)
    {
        const bool reference = i % 2;
        const char *const format = formats[i / 2 % COUNT(formats)];
        const char *const *const side = beside[i / 2 / COUNT(formats) % COUNT(beside)];
        const size_t before = *side[0] ? words[i / 2 / COUNT(formats) / COUNT(beside)] : 0;
        char call[64];
        char text[768];
        char typed[768];
        int length = snprintf(call, sizeof(call), "%s(%s: \"%s\"){CD}",
                              reference ? "\\heading" : "\\footnote",
                              reference ? "t, numbering" : "numbering", format);
        CHECK(length > 0 && (size_t)length < sizeof(call));
        const char *const own = reference ? "\\ref(t)" : call;
        length = snprintf(text, sizeof(text), "%s%s%.*s%s", reference ? call : "",
                          reference ? "\n\n" : "", (int)before * 3,
                          "nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn "
                          "nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn nn ",
                          side[0]);
        CHECK(length >= 0 && (size_t)length < sizeof(text));
        const size_t start = (size_t)length;
        const size_t end = start + strlen(own);
        length = snprintf(text + start, sizeof(text) - start, "%s%s%s", own, side[1],
                          *side[1] ? "nnnnnnnnnnnnnnnnnnnn nn nn" : "");
        CHECK(length > 0 && (size_t)length < sizeof(text) - start);
        length = snprintf(typed, sizeof(typed), "%.*sq%s", (int)end, text, text + end);
        CHECK(length > 0 && (size_t)length < sizeof(typed));
        document d;
        litryn_live_edit_target at;
        litryn_inspection_identity id;
        litryn_native_edit_hit before_it, after_it, back, past;
        CHECK(document_open(&d, text) && byte_stop(d.session, sizeof(head) - 1 + start, &at));
        const litryn_native_edit *const index = caret_index(&d, &id);
        CHECK(litryn_native_edit_stop_get(index, id, at.anchor, &before_it.stop) == LITRYN_OK &&
              litryn_native_edit_move(index, id, before_it.stop.id, LITRYN_NATIVE_EDIT_RIGHT,
                                      before_it.stop.x, &after_it) == LITRYN_OK &&
              after_it.outcome == LITRYN_NATIVE_EDIT_CARET);
        CHECK(litryn_native_edit_move(index, id, after_it.stop.id, LITRYN_NATIVE_EDIT_LEFT,
                                      after_it.stop.x, &back) == LITRYN_OK &&
              back.outcome == LITRYN_NATIVE_EDIT_CARET &&
              back.stop.logical == before_it.stop.logical);
        CHECK(litryn_native_edit_move(index, id, after_it.stop.id, LITRYN_NATIVE_EDIT_RIGHT,
                                      after_it.stop.x, &past) == LITRYN_OK &&
              (past.outcome == LITRYN_NATIVE_EDIT_CARET) == (*side[1] != 0));
        ending += *side[1] && past.stop.line != after_it.stop.line;
        CHECK(target_of(d.session, after_it.stop.id, after_it.stop.id, &at) &&
              changes(&d, written(at, "q"), text, typed) && document_close(&d));
        ++count;
    }
    CHECK(ending && ending < count);
    printf("PASS %zu numbers of notes and references end at their commands, %zu at a line's end\n",
           count, ending);
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    session_native.reuse_plans = true;
    session_native.verify_pages = true;
    const bool passed = each_text_is_a_group() && arrows_pass_the_rest() &&
                        paragraphs_are_their_texts() && whole_text_changes() &&
                        two_texts_are_refused() && labels_end_at_their_commands();
    litryn_font_opentype_destroy(session_native.fonts);
    return passed && !fonts.live_count ? 0 : 1;
}
