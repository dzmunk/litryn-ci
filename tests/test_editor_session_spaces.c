/* What a deletion does with the spaces beside it (EDITING "The space beside a deletion"): a deleted
 * selection takes along the one that parts nothing any more, a key at a caret none, in each body a
 * text stands in and beside each thing a line holds; and what an edit does with a soft hyphen
 * before it (tests/deleted_spaces.txt). What edits of selections and at carets make of lists,
 * blocks, tables and comments, with the caret they leave (tests/edited_texts.txt). */
#include "live_session_internal.h"
#include "test_editor_session.h"
#include "test_marked_text.h"
#include "test_session_families.h"

/* The ways the page deletes the same words. */
typedef enum deletion
{
    SELECTED, /* Selected forwards, then deleted, */
    SELECTED_BACK,
    BACKSPACE, /* by a key at a caret on either side that takes as much, a word's, */
    DELETE_KEY,
    TYPED, /* and with the letter x, a hyphen or a paragraph's break in their place. */
    HYPHENED,
    ENTERED,
    SPACED, /* A space, a bracket and two typed there. */
    BRACKETED,
    BRACKETS,
    PASTED, /* The text a row names. */
    DELETIONS,
    /* Two edits, the second at the caret the first leaves: deleted, or Enter, and x typed there
     * with the formats that leaves; Enter, and Backspace. */
    AT_ONCE = DELETIONS,
    ENTERED_ON,
    AND_BACK,
    /* A key pressed twice, which chooses what stands apart and then takes it. */
    BACKSPACE_TWICE,
    DELETE_TWICE,
    REFUSED /* A key that is refused. */
} deletion;

static char pasted[64];

static const struct
{
    const char *name;
    litryn_live_edit_action action;
    const char *text;
} deletion_kinds[DELETIONS] = {
    {"selected", LITRYN_LIVE_EDIT_REPLACE_RANGE, ""},
    {"selected backwards", LITRYN_LIVE_EDIT_REPLACE_RANGE, ""},
    {"Backspace", LITRYN_LIVE_EDIT_DELETE_BACKWARD, ""},
    {"Delete", LITRYN_LIVE_EDIT_DELETE_FORWARD, ""},
    {"typed over", LITRYN_LIVE_EDIT_REPLACE_RANGE, "x"},
    {"a hyphen over", LITRYN_LIVE_EDIT_REPLACE_RANGE, "-"},
    {"Enter over", LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, ""},
    {"a space over", LITRYN_LIVE_EDIT_REPLACE_RANGE, " "},
    {"a bracket over", LITRYN_LIVE_EDIT_REPLACE_RANGE, "["},
    {"two brackets over", LITRYN_LIVE_EDIT_REPLACE_RANGE, "[["},
    {"pasted over", LITRYN_LIVE_EDIT_REPLACE_RANGE, pasted},
};

/* Read up to the colon into `pasted`, with `⏎` a line feed and `¶` a paragraph break.
 * Return the expected result and its length. */
static const char *pasted_read(const char *line, size_t *length)
{
    static const struct
    {
        const char *sign, *stands;
    } signs[] = {{"\xE2\x8F\x8E", "\n"}, {"\xC2\xB6", LITRYN_EDIT_PARAGRAPH_BREAK}};

    const char *const end = line + *length;
    size_t n = 0;
    while (end - line > 1 && !(line[0] == ':' && line[1] == ' '))
    {
        const char *put = line;
        size_t from = 1;
        size_t to = 1;
        for (size_t i = 0; i < COUNT(signs); ++i)
        {
            const size_t sign = strlen(signs[i].sign);
            if ((size_t)(end - line) >= sign && !memcmp(line, signs[i].sign, sign))
            {
                put = signs[i].stands;
                from = sign;
                to = strlen(put);
            }
        }
        CHECK(n + to < sizeof(pasted));
        memcpy(pasted + n, put, to);
        n += to;
        line += from;
    }
    CHECK(end - line > 1);
    pasted[n] = 0;
    *length = (size_t)(end - line) - 2;
    return line + 2;
}

/* Whether the page's selection, or its caret, stands at the marks of `want` in the source. */
static bool stands_at(document *d, const marked_text *want)
{
    litryn_live_edit_target target;
    native_selection p;
    if (!settled_selection(d->session, &target) ||
        litryn_live_selection_get(d->session->live, target, &p) != LITRYN_OK)
    {
        d->from = d->to = SIZE_MAX;
        return false;
    }
    d->from = p.source.start;
    d->to = p.source.start + p.source.length;
    return d->from == sizeof(declared) - 1 + want->from && d->to == sizeof(declared) - 1 + want->to;
}

/* Whether a caret Source is told, `at` in the text of `want`, is the page's at its marks: there, or
 * with no more between them than an object's own line ending or the spaces before it on its line,
 * or the opening of a command. */
static bool same_caret(const marked_text *want, size_t at)
{
    const char *const between = want->bytes + at;
    const size_t length = want->from - at;
    size_t past = want->from;
    while (past < at && want->bytes[past] == ' ')
    {
        ++past;
    }
    return (at == past && (at == want->from || *between == '\\')) ||
           (at < want->from && ((length == 1 && *between == '\n') ||
                                (*between == '\\' && between[length - 1] == '{')));
}

/* Whether `at` stands in the braces of a call that hold no text, in which the page has no caret,
 * and the page's stands beside that call: past no more than spaces and what else ends there. */
static bool in_empty_braces(const marked_text *want, size_t at)
{
    const char *const text = want->bytes;
    size_t open = at;
    size_t close = at + strspn(text + at, " \n");
    while (open && (text[open - 1] == ' ' || text[open - 1] == '\n'))
    {
        --open;
    }
    while (!strncmp(text + close, "--", 2))
    {
        close += strcspn(text + close, "\n");
        close += strspn(text + close, " \n");
    }
    if (!open || text[open - 1] != '{' || text[close] != '}')
    {
        return false;
    }
    if (want->from > close)
    {
        return close + strspn(text + close, "} ") >= want->from;
    }
    while (open && text[open] != '\\')
    {
        --open;
    }
    while (open > want->from && text[open - 1] == ' ')
    {
        --open;
    }
    return open == want->from;
}

/* Whether the document shows what its source shows read alone. */
static bool shows_alone(document *d, const marked_text *text)
{
    document alone;
    litryn_vector facts[2];
    CHECK(document_open(&alone, text));
    litryn_editor_session *const sessions[2] = {d->session, alone.session};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(sessions[i], &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(litryn_editor_session_facts(sessions[i], report.revision, report.publication,
                                          16 * 1024 * 1024, &facts[i]) == LITRYN_OK);
    }
    const bool same = same_proof(&facts[0], &facts[1]);
    litryn_vector_destroy(&facts[0]);
    litryn_vector_destroy(&facts[1]);
    return document_close(&alone) && same;
}

/* The selection in Source after an Undo or Redo, in bytes of this paginate's text. */
static bool step_places(document *d, litryn_editor_command_kind kind, size_t places[2])
{
    litryn_editor_receipt receipt;
    CHECK(execute(d, (litryn_editor_command){.kind = kind}, &receipt) &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.has_selection &&
          ready(d->session));
    const size_t units[2] = {receipt.selection_from, receipt.selection_to};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_source_projection_to_byte(d->session->projection,
                                               litryn_editor_session_state(d->session).revision,
                                               units[i], &places[i]) == LITRYN_OK &&
              places[i] >= sizeof(declared) - 1);
        places[i] -= sizeof(declared) - 1;
    }
    return true;
}

/* One step of the history: the paginate holds `want` again, and Source is told its selection, from
 * the place `anchor` to `head`; for a caret, where they are one, the page's stands there too. */
static bool stepped(document *d, litryn_editor_command_kind kind, const marked_text *want,
                    size_t anchor, size_t head)
{
    size_t places[2] = {0};
    CHECK(step_places(d, kind, places));
    marked_text caret = *want;
    caret.from = caret.to = head;
    const bool holds =
        holds_text(d, want, false) &&
        (anchor == head ? places[0] == places[1] && stands_at(d, &caret) &&
                              (same_caret(&caret, places[0]) || in_empty_braces(&caret, places[0]))
                        : places[0] == anchor && places[1] == head);
    if (!holds)
    {
        fprintf(stderr, "  from %zu to %zu, wanted %zu and %zu\n", places[0], places[1], anchor,
                head);
        text_told(d, kind == LITRYN_EDITOR_UNDO ? "undone" : "redone");
    }
    return holds;
}

/* The words marked in `text`, which the open document holds, deleted `how`: the source is that of
 * `want`, the caret at its marks; one Undo step gives the bytes and the selection back, a key's
 * caret where it was, one Redo the others. */
static bool deletes(document *d, const marked_text *text, const marked_text *want, deletion how)
{
    const size_t head = sizeof(declared) - 1;
    const bool back = how == SELECTED_BACK || how == BACKSPACE;
    const bool key = how == BACKSPACE || how == DELETE_KEY;
    const size_t anchor = back ? text->to : text->from;
    const size_t focus = key ? anchor : back ? text->from : text->to;
    litryn_editor_command deleted = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .action = deletion_kinds[how].action,
                                     .text = deletion_kinds[how].text,
                                     .length = strlen(deletion_kinds[how].text)};
    litryn_editor_receipt receipt;
    d->from = head + text->from;
    d->to = head + text->to;
    if (!selected(d, &deleted.target) && !ends_selected(d, &deleted.target))
    {
        text_told(d, "not selected");
        return false;
    }
    CHECK(!back ||
          target_of(d->session, deleted.target.focus, deleted.target.anchor, &deleted.target));
    CHECK(execute(d, deleted, &receipt));
    const bool stands = receipt.status == LITRYN_OK && stands_at(d, want);
    if (!stands || !holds_text(d, want, false))
    {
        text_told(d, deletion_kinds[how].name);
        return false;
    }
    CHECK(how == SELECTED_BACK || key || shows_alone(d, want));
    return stepped(d, LITRYN_EDITOR_UNDO, text, anchor, focus) &&
           stepped(d, LITRYN_EDITOR_REDO, want, want->from, want->from) &&
           stepped(d, LITRYN_EDITOR_UNDO, text, anchor, focus);
}

/* The two edits of `how`, those of AT_ONCE one typing run: the source is that of `want`, the caret
 * at its marks; two Undo steps. */
static bool edits_twice(document *d, const marked_text *text, const marked_text *want, deletion how)
{
    const bool typed = how != AND_BACK;
    litryn_editor_receipt receipt = {0};
    for (size_t step = 0; step < 2; ++step)
    {
        const bool enter = !step && how != AT_ONCE;
        const litryn_editor_typing_format left = {
            .kind = LITRYN_EDITOR_TYPING_KEPT,
            .revision = litryn_editor_session_state(d->session).revision};
        litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .action = enter   ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                             : typed ? LITRYN_LIVE_EDIT_REPLACE_RANGE
                                                     : LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                   .typing = typed && !enter ? 5 : 0,
                                   .text = "x",
                                   .length = typed && step,
                                   .formats = &left,
                                   .format_count = typed && receipt.formats_kept};
        d->from = sizeof(declared) - 1 + text->from;
        d->to = sizeof(declared) - 1 + text->to;
        CHECK(step ? settled_selection(d->session, &c.target)
                   : selected(d, &c.target) || ends_selected(d, &c.target));
        CHECK(execute(d, c, &receipt) && receipt.status == LITRYN_OK && receipt.update.committed);
    }
    if (!stands_at(d, want) || !holds_text(d, want, false))
    {
        text_told(d, !typed              ? "Enter and Backspace"
                     : how == ENTERED_ON ? "Enter, and typed"
                                         : "typed at once");
        return false;
    }
    CHECK(shows_alone(d, want));
    CHECK(execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
          receipt.status == LITRYN_OK && ready(d->session));
    return stepped(d, LITRYN_EDITOR_UNDO, text, text->from, text->to);
}

/* Undo of a key that took the call at [from, to) of `text`: the call is selected again. The step of
 * one the page does not show is an object's, which reports the bytes it gives back. */
static bool gives_back(document *d, const marked_text *text, size_t from, size_t to, bool shown)
{
    if (shown)
    {
        return stepped(d, LITRYN_EDITOR_UNDO, text, from, to);
    }
    litryn_editor_receipt receipt;
    CHECK(execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
          receipt.status == LITRYN_OK && ready(d->session));
    return receipt.history_object && receipt.selection_from <= from + sizeof(declared) - 1 &&
           receipt.selection_to >= to + sizeof(declared) - 1 && holds_text(d, text, false);
}

/* The key of `how` pressed twice at the caret of `text`: the first chooses the call that stands
 * apart beside it and changes nothing, the second takes it, and the source is that of `want`, the
 * caret at its marks; one Undo step gives the call back, chosen. */
static bool chooses(document *d, const marked_text *text, const marked_text *want, deletion how)
{
    litryn_editor_command key = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                 .action = how == BACKSPACE_TWICE
                                               ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                               : LITRYN_LIVE_EDIT_DELETE_FORWARD};
    litryn_editor_receipt receipt;
    d->from = sizeof(declared) - 1 + text->from;
    d->to = sizeof(declared) - 1 + text->to;
    CHECK(selected(d, &key.target) && execute(d, key, &receipt));
    const bool chosen = receipt.status == LITRYN_OK && !receipt.update.committed &&
                        receipt.has_selection && holds_text(d, text, false);
    /* The table's texts are ASCII, whose units are bytes. */
    const size_t from = receipt.selection_from - (sizeof(declared) - 1);
    const size_t to = receipt.selection_to - (sizeof(declared) - 1);
    /* A table of contents has no place of its own on the page: it is taken by its number among
     * what stands in the text. */
    const bool shown = receipt.reveal.epoch;
    key = shown ? (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                          .target = receipt.reveal,
                                          .taking = true}
                : (litryn_editor_command){.kind = LITRYN_EDITOR_TEXT_OBJECT_DELETE,
                                          .target = {.publication = key.target.publication},
                                          .text = (const unsigned char *)"text",
                                          .length = 4,
                                          .taking = true};
    bool taken = false;
    for (int turn = 0; chosen && !taken && turn < (shown ? 1 : 9); ++turn, ++key.from)
    {
        CHECK(execute(d, key, &receipt));
        taken = receipt.status == LITRYN_OK;
    }
    if (!taken || !stands_at(d, want) || !holds_text(d, want, false))
    {
        text_told(d, chosen ? "chosen and taken" : "not chosen");
        return false;
    }
    CHECK(shows_alone(d, want));
    if (!gives_back(d, text, from, to, shown))
    {
        text_told(d, "chosen, taken and undone");
        return false;
    }
    return !shown || (stepped(d, LITRYN_EDITOR_REDO, want, want->from, want->from) &&
                      stepped(d, LITRYN_EDITOR_UNDO, text, from, to));
}

/* A key at the marks, refused for the reason named: the bytes, their revision, the history and the
 * selection stay as they are. */
static bool refuses(document *d, const marked_text *text, deletion key, const char *reason,
                    size_t length)
{
    static const struct
    {
        const char *name;
        litryn_live_edit_refusal refusal;
    } reasons[] = {{"problem", LITRYN_LIVE_EDIT_REFUSAL_PROBLEM},
                   {"caption", LITRYN_LIVE_EDIT_REFUSAL_CAPTION},
                   {"cell boundary", LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY}};

    size_t k = 0;
    while (k < COUNT(reasons) &&
           (strlen(reasons[k].name) != length || strncmp(reasons[k].name, reason, length) != 0))
    {
        ++k;
    }
    CHECK(k < COUNT(reasons));
    litryn_editor_command command = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .action = deletion_kinds[key].action,
                                     .typing = key == TYPED ? 5 : 0,
                                     .text = deletion_kinds[key].text,
                                     .length = strlen(deletion_kinds[key].text)};
    d->from = sizeof(declared) - 1 + text->from;
    d->to = sizeof(declared) - 1 + text->to;
    CHECK(selected(d, &command.target) || ends_selected(d, &command.target));
    const litryn_u64 revision = litryn_editor_session_state(d->session).revision;
    const litryn_source_history_info history = litryn_editor_session_history(d->session);
    litryn_editor_receipt receipt;
    native_selection p;
    CHECK(execute(d, command, &receipt));
    const litryn_source_history_info after = litryn_editor_session_history(d->session);
    const bool right =
        receipt.status != LITRYN_OK && !receipt.update.committed &&
        receipt.edit_refusal == (unsigned)reasons[k].refusal && receipt.has_selection &&
        holds_text(d, text, false) &&
        litryn_editor_session_state(d->session).revision == revision &&
        after.steps == history.steps && after.cursor == history.cursor &&
        after.content == history.content &&
        litryn_live_selection_get(d->session->live, command.target, &p) == LITRYN_OK &&
        p.source.start == sizeof(declared) - 1 + text->from &&
        p.source.start + p.source.length == sizeof(declared) - 1 + text->to;
    if (!right)
    {
        fprintf(stderr, "  status %d, refusal %u\n", (int)receipt.status, receipt.edit_refusal);
        text_told(d, deletion_kinds[key].name);
    }
    return right;
}

/* The words deleted as a selection, or with `key` by one. */
static bool deletes_both(document *d, const marked_text *text, const marked_text *want, bool key)
{
    return deletes(d, text, want, key ? BACKSPACE : SELECTED) &&
           deletes(d, text, want, key ? DELETE_KEY : SELECTED_BACK);
}

/* The words marked in `text`, of the open document, as a copy takes them. */
static bool copied(document *d, const marked_text *text, char *words, size_t capacity,
                   size_t *length, litryn_vector *source, litryn_live_edit_target *target)
{
    d->from = sizeof(declared) - 1 + text->from;
    d->to = sizeof(declared) - 1 + text->to;
    CHECK((selected(d, target) || ends_selected(d, target)) &&
          litryn_vector_init(source, litryn_allocator_system(), 1, 1) == LITRYN_OK &&
          litryn_editor_session_extract(d->session, *target, words, capacity, length) ==
              LITRYN_OK &&
          litryn_editor_session_copy_source(d->session, *target, source) == LITRYN_OK);
    return true;
}

/* The words marked in `text`, which the open document holds, cut, and pasted at the caret that
 * leaves in `left`: the source is that of `want`, the caret at its marks, two Undo steps. */
static bool returns(document *d, const marked_text *text, const marked_text *left,
                    const marked_text *want)
{
    litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
    litryn_editor_receipt receipt;
    litryn_vector source;
    static char words[1024];
    size_t length;
    CHECK(copied(d, text, words, sizeof(words), &length, &source, &c.target));
    CHECK(execute(d, c, &receipt) && receipt.status == LITRYN_OK && stands_at(d, left));
    /* The page sends back the formats left by Cut, even when the paste carries source. */
    const litryn_editor_typing_format left_by_cut = {
        .kind = LITRYN_EDITOR_TYPING_KEPT,
        .revision = litryn_editor_session_state(d->session).revision};
    c.formats = &left_by_cut;
    c.format_count = receipt.formats_kept;
    CHECK(settled_selection(d->session, &c.target));
    c.text = words;
    c.length = length;
    c.source = source.data;
    c.source_length = source.length;
    CHECK(execute(d, c, &receipt));
    const bool stands = receipt.status == LITRYN_OK && stands_at(d, want);
    litryn_vector_destroy(&source);
    if (!stands || !holds_text(d, want, false))
    {
        text_told(d, "pasted back");
        return false;
    }
    return stepped(d, LITRYN_EDITOR_UNDO, left, left->from, left->from) &&
           stepped(d, LITRYN_EDITOR_UNDO, text, text->from, text->to);
}

/* Each text of the table `path`: its words, or its caret, and what stands in the source where they
 * are deleted as a selection, by a key, for what is typed or pasted, before what is typed at once
 * or behind Enter, by Enter and Backspace after it or by a key pressed twice, or why a key there is
 * refused; `returned`, and cut and pasted back they are there again. A line after `-- ` tells what
 * the texts below it show. */
static bool table_holds(const char *path, size_t least, bool returned)
{
    static const struct
    {
        const char *named;
        deletion ways[2];
    } kinds[] = {{"  selection: ", {SELECTED, SELECTED_BACK}},
                 {"  key: ", {BACKSPACE, DELETE_KEY}},
                 {"  typed: ", {TYPED, TYPED}},
                 {"  hyphen: ", {HYPHENED, HYPHENED}},
                 {"  enter: ", {ENTERED, ENTERED}},
                 {"  space: ", {SPACED, SPACED}},
                 {"  bracket: ", {BRACKETED, BRACKETED}},
                 {"  brackets: ", {BRACKETS, BRACKETS}},
                 {"  pasted ", {PASTED, PASTED}},
                 {"  backspace: ", {BACKSPACE, BACKSPACE}},
                 {"  delete: ", {DELETE_KEY, DELETE_KEY}},
                 {"  at once: ", {AT_ONCE, AT_ONCE}},
                 {"  enter and type: ", {ENTERED_ON, ENTERED_ON}},
                 {"  and back: ", {AND_BACK, AND_BACK}},
                 {"  backspace twice: ", {BACKSPACE_TWICE, BACKSPACE_TWICE}},
                 {"  delete twice: ", {DELETE_TWICE, DELETE_TWICE}},
                 {"  no typed: ", {REFUSED, TYPED}},
                 {"  no space: ", {REFUSED, SPACED}},
                 {"  no pasted ", {REFUSED, PASTED}},
                 {"  no enter: ", {REFUSED, ENTERED}},
                 {"  no backspace: ", {REFUSED, BACKSPACE}}};

    static marked_text text, want;
    litryn_vector file;
    CHECK(read_fixture(path, &file));
    const char *const bytes = (const char *)file.data;
    document d = {0};
    size_t texts = 0;
    size_t failed = 0;
    const char *source = NULL;
    int source_length = 0;
    for (size_t at = 0; at < file.length;)
    {
        const char *const line = bytes + at;
        const char *const end = memchr(line, '\n', file.length - at);
        CHECK(end);
        const size_t length = (size_t)(end - line);
        size_t kind = 0;
        while (kind < COUNT(kinds) &&
               strncmp(line, kinds[kind].named, strlen(kinds[kind].named)) != 0)
        {
            ++kind;
        }
        at += length + 1;
        if (kind < COUNT(kinds))
        {
            const size_t named = strlen(kinds[kind].named);
            const deletion *const ways = kinds[kind].ways;
            size_t wanted_length = length - named;
            const char *const wanted =
                ways[1] == PASTED ? pasted_read(line + named, &wanted_length) : line + named;
            CHECK(wanted && (ways[0] == REFUSED || marked_read(wanted, wanted_length, &want)));
            if (ways[0] == REFUSED           ? !refuses(&d, &text, ways[1], wanted, wanted_length)
                : ways[0] >= BACKSPACE_TWICE ? !chooses(&d, &text, &want, ways[0])
                : ways[0] >= DELETIONS
                    ? !edits_twice(&d, &text, &want, ways[0])
                    : !deletes(&d, &text, &want, ways[0]) ||
                          (ways[1] != ways[0] && !deletes(&d, &text, &want, ways[1])))
            {
                fprintf(stderr, "  %.*s\n%.*s\n", source_length, source, (int)length, line);
                ++failed;
                CHECK(document_close(&d) && document_open(&d, &text));
            }
            marked_text back = text;
            back.from = back.to;
            if (returned && !kind && !returns(&d, &text, &want, &back))
            {
                fprintf(stderr, "  %.*s\n", source_length, source);
                ++failed;
                CHECK(document_close(&d) && document_open(&d, &text));
            }
        }
        else if (length && strncmp(line, "-- ", 3))
        {
            CHECK(!d.session || document_close(&d));
            CHECK(marked_read(line, length, &text) && document_open(&d, &text));
            source = line;
            source_length = (int)length;
            ++texts;
        }
    }
    CHECK(document_close(&d));
    litryn_vector_destroy(&file);
    CHECK(!failed && texts >= least);
    printf("PASS %zu texts of %s hold as edited, the caret where it is wanted; one Undo step each, "
           "the words selected again\n",
           texts, path + sizeof(LITRYN_TEST_ROOT));
    return true;
}

/* What a body of three words is after its text's end. */
typedef enum body_end
{
    ENDS,    /* Its own end is an edge. */
    GOES_ON, /* A space and more of the paragraph follow. */
    CODE     /* It is code, whose spaces are its own. */
} body_end;

/* In each body, its first, middle and last word deleted. */
static bool bodies_hold(void)
{
    static const struct
    {
        const char *before, *after;
        body_end end;
    } bodies[] = {
        {"", "", ENDS},
        {"\\strong{", "}", ENDS},
        {"alpha \\strong{", "} gamma", GOES_ON},
        {"alpha \\emph{", "} gamma", GOES_ON},
        {"alpha \\strike{", "} gamma", GOES_ON},
        {"alpha \\underline{", "} gamma", GOES_ON},
        {"alpha \\color(red){", "} gamma", GOES_ON},
        {"alpha \\format(font-size: 14pt){", "} gamma", GOES_ON},
        {"alpha \\format(heavy){", "} gamma", GOES_ON},
        {"alpha \\strong{\\emph{", "}} gamma", GOES_ON},
        {"alpha \\link(\"https://example.org\"){", "} gamma", GOES_ON},
        {"alpha \\nobreak{", "} gamma", GOES_ON},
        {"alpha ^{", "} gamma", GOES_ON},
        {"alpha \\verb{", "} gamma", CODE},
        {"alpha \\verb[[", "]] gamma", CODE},
        {"\\verbatim{\n", "\nfour\n}", CODE},
        {"\\heading{", "}\n\nFour", ENDS},
        {"\\title{", "}\n\nFour", ENDS},
        {"\\quote{", "}", ENDS},
        {"\\block(space-after: 6pt){", "}", ENDS},
        {"\\block(space-after: 6pt){", "\n\nfour}", ENDS},
        {"\\block(space-after: 6pt){\n  Four.\n\n  ", "\n}", ENDS},
        {"\\block{\\quote{", "}}", ENDS},
        {"\\list{\n  \\item{", "}\n  \\item{Four}\n}", ENDS},
        {"\\table{\\row{", " | Four}}", ENDS},
        {"\\table{\\row{Four | ", "}\n\\row{Five | Six}}", ENDS},
        {"\\table{\\row{\\cell{", "} | Four}}", ENDS},
        {"\\figure{\\rectangle(width: 3mm, height: 2mm)\\caption{", "}}", ENDS},
        {"Text\\footnote{", "} more", ENDS},
        {"Text\\endnote{", "} more\n\n\\endnotes", ENDS},
        /* A second text's, in the same document. */
        {"Four.\n}\n\\paginate(more){\n", "", ENDS},
    };

    static const char *const words[3] = {"‹one› two three", "one ‹two› three", "one two ‹three›"};
    static const char *const left[3] = {"‹›two three", "one ‹›three", "one two‹›"};
    static const char *const in_code[3] = {"‹› two three", "one ‹› three", "one two ‹›"};
    static const char *const by_key[3] = {"‹›\\space()two three", "one ‹›\\space()three",
                                          "one two\\space‹›"};
    static marked_text text, want;
    size_t failed = 0;
    for (size_t b = 0; b < COUNT(bodies); ++b)
    {
        for (size_t w = 0; w < 3; ++w)
        {
            const bool code = bodies[b].end == CODE;
            document d;
            char line[512];
            int length =
                snprintf(line, sizeof(line), "%s%s%s", bodies[b].before, words[w], bodies[b].after);
            CHECK(marked_read(line, (size_t)length, &text) && document_open(&d, &text));
            length = snprintf(line, sizeof(line), "%s%s%s", bodies[b].before,
                              code ? in_code[w] : left[w], bodies[b].after);
            CHECK(marked_read(line, (size_t)length, &want));
            bool holds = deletes_both(&d, &text, &want, false);
            if (w == 2 && bodies[b].end == GOES_ON)
            {
                /* The space after the body, the later of the two, is the one written so. */
                const size_t closers = strcspn(bodies[b].after, " ");
                length =
                    snprintf(line, sizeof(line), "%sone two ‹›%.*s\\space()%s", bodies[b].before,
                             (int)closers, bodies[b].after, bodies[b].after + closers + 1);
            }
            else
            {
                length = snprintf(line, sizeof(line), "%s%s%s", bodies[b].before,
                                  code ? in_code[w] : by_key[w], bodies[b].after);
            }
            CHECK(marked_read(line, (size_t)length, &want));
            holds = holds && deletes_both(&d, &text, &want, true);
            if (!holds)
            {
                fprintf(stderr, "  %s%s%s\n  wanted %s\n", bodies[b].before, words[w],
                        bodies[b].after, line);
                ++failed;
            }
            CHECK(document_close(&d));
        }
    }
    CHECK(!failed);
    puts("PASS in each body a text stands in, code apart, a word deleted at its start, in its "
         "middle "
         "and at its end leaves one space or none, by a key both");
    return true;
}

/* A paste of anything else, at another caret or after anything else was done goes in as any paste
 * does. The steps after the marked words are copied: D deletes them, P pastes them at the caret,
 * O another word, S that word with a source; U and R undo and redo, X types x, B is Backspace. */
static bool other_pastes_hold(void)
{
    static const struct
    {
        const char *text, *steps, *want;
    } cases[] = {
        {"one ‹two› three", "DP", "one two‹› three"},
        {"one ‹two› three", "DPP", "one twotwo‹› three"},
        {"one ‹two› three", "DO", "one six‹›three"},
        {"one ‹two› three", "DS", "one \\strong{six‹›}three"},
        {"one ‹two› three", "DURP", "one two‹›three"},
        {"one ‹two› three", "DXBP", "one two‹›three"},
        {"one ‹two› three", "DPUP", "one two‹›three"},
        {"one \\strong{‹two›} three", "DP", "one \\strong{two‹›} three"},
        {"one \\strong{‹two›} three", "DURP", "one \\strong{two‹›}three"},
        {"one ‹two¶three› four", "DP", "one two¶three‹› four"},
        {"one ‹two¶three› four", "DXBP", "one two¶three‹›four"},
    };

    static marked_text text, want;
    size_t failed = 0;
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        document d;
        litryn_vector source;
        char words[64];
        size_t length;
        litryn_live_edit_target target;
        CHECK(marked_read(cases[i].text, strlen(cases[i].text), &text) &&
              marked_read(cases[i].want, strlen(cases[i].want), &want) &&
              document_open(&d, &text) &&
              copied(&d, &text, words, sizeof(words), &length, &source, &target));
        for (const char *step = cases[i].steps; *step; ++step)
        {
            static const char other[] = "six", strong[] = "\\strong{six}";
            litryn_editor_command c = {.kind = *step == 'U'   ? LITRYN_EDITOR_UNDO
                                               : *step == 'R' ? LITRYN_EDITOR_REDO
                                                              : LITRYN_EDITOR_VISUAL_EDIT,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
            litryn_editor_receipt receipt;
            if (*step == 'P')
            {
                c.text = words;
                c.length = length;
                c.source = source.data;
                c.source_length = source.length;
            }
            else if (*step == 'O' || *step == 'S')
            {
                c.text = other;
                c.length = sizeof(other) - 1;
                c.source = *step == 'S' ? strong : NULL;
                c.source_length = *step == 'S' ? sizeof(strong) - 1 : 0;
            }
            else if (*step == 'X')
            {
                c.text = "x";
                c.length = 1;
            }
            else if (*step == 'B')
            {
                c.action = LITRYN_LIVE_EDIT_DELETE_BACKWARD;
            }
            CHECK(step == cases[i].steps || settled_selection(d.session, &target));
            if (c.kind == LITRYN_EDITOR_VISUAL_EDIT)
            {
                c.target = target;
            }
            CHECK(execute(&d, c, &receipt) && receipt.status == LITRYN_OK &&
                  receipt.update.committed);
        }
        if (!stands_at(&d, &want) || !holds_text(&d, &want, false))
        {
            text_told(&d, cases[i].steps);
            fprintf(stderr, "  %s\n  wanted %s\n", cases[i].text, cases[i].want);
            ++failed;
        }
        litryn_vector_destroy(&source);
        CHECK(document_close(&d));
    }
    CHECK(!failed);
    puts("PASS what was copied and deleted comes back whole at the caret that left, and only "
         "there, just after and as it was");
    return true;
}

/* Text typed or pasted over a selection that shows it already writes nothing, and the caret goes
 * after it whichever end the selection was made from: an x typed next stands there. */
static bool typed_over_itself(void)
{
    static const struct
    {
        const char *text, *typed, *source, *next;
    } rows[] = {{"One ‹t›wo", "t", NULL, "One tx‹›wo"},
                {"One ‹two› three", "two", NULL, "One twox‹› three"},
                {"One \\strong{‹two›} three", "two", NULL, "One \\strong{twox‹›} three"},
                {"One ‹\\space› two", " ", NULL, "One \\space()x‹› two"},
                {"One \\verb{‹two›} three", "two", NULL, "One \\verb{twox‹›} three"},
                {"One ‹two›¶Three", "two", "two", "One twox‹›¶Three"},
                {"One ‹two¶Thr›ee", "two\nThr", "two\n\nThr", "One two¶Thrx‹›ee"},
                {"One‹¶›Two", NULL, NULL, "One¶x‹›Two"},
                {"One‹¶›\\blankline¶Two", NULL, NULL, "One¶x‹›¶Two"},
                {"\\block{⏎  One‹¶  ›Two⏎}", NULL, NULL, "\\block{⏎  One¶  x‹›Two⏎}"}};

    bool passed = true;
    for (size_t i = 0; i < 2 * COUNT(rows); ++i)
    {
        const size_t row = i / 2;
        marked_text text;
        marked_text next;
        document d;
        litryn_live_edit_target words;
        litryn_editor_receipt receipt;
        CHECK(marked_read(rows[row].text, strlen(rows[row].text), &text) &&
              marked_read(rows[row].next, strlen(rows[row].next), &next) &&
              document_open(&d, &text) && (selected(&d, &words) || ends_selected(&d, &words)));
        if (i % 2)
        {
            CHECK(target_of(d.session, words.focus, words.anchor, &words));
        }
        const litryn_editor_command again = {
            .kind = LITRYN_EDITOR_VISUAL_EDIT,
            .target = words,
            .action =
                rows[row].typed ? LITRYN_LIVE_EDIT_REPLACE_RANGE : LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
            .text = rows[row].typed,
            .length = rows[row].typed ? strlen(rows[row].typed) : 0,
            .source = rows[row].source,
            .source_length = rows[row].source ? strlen(rows[row].source) : 0};
        CHECK(execute(&d, again, &receipt));
        const litryn_live_edit_target caret = receipt.reveal;
        bool right = receipt.status == LITRYN_OK && !receipt.update.committed &&
                     holds_text(&d, &text, false) &&
                     !litryn_editor_session_history(d.session).steps &&
                     caret.publication == words.publication && caret.anchor == caret.focus;
        const litryn_editor_command more = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                            .target = caret,
                                            .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                            .text = "x",
                                            .length = 1};
        CHECK(execute(&d, more, &receipt));
        right = right && receipt.status == LITRYN_OK && ready(d.session) && stands_at(&d, &next) &&
                holds_text(&d, &next, true);
        if (!right)
        {
            fprintf(stderr, "%s, %s\n", rows[row].text, i % 2 ? "from its end" : "from its start");
            text_told(&d, "left:");
            passed = false;
        }
        CHECK(document_close(&d));
    }
    CHECK(passed);
    puts("PASS text typed or pasted over what shows it already, and Enter over just a paragraph's "
         "break, change nothing, the caret after it");
    return true;
}

/* The first newline in a newly opened, blank body is mapped but prints nothing. Its
 * beginning is also the empty paragraph's marker. Reveal from Source must reach the
 * same stop as walking the page, including in the second text of the document. */
static bool reveal_empty_text(void)
{
    static const char *const heads[] = {"\\paginate{", "\\paginate(before){A}\n\\paginate{",
                                        "\\paginate(before){A}\n\\paginate(named){"};
    marked_text empty;
    marked_text typed;
    CHECK(marked_read("‹›⏎", strlen("‹›⏎"), &empty) && marked_read("⏎X‹›", strlen("⏎X‹›"), &typed));
    for (size_t i = 0; i < COUNT(heads); ++i)
    {
        document d;
        litryn_live_edit_target shown;
        CHECK(document_open_after(&d, heads[i], &empty) && selected(&d, &shown));
        litryn_editor_receipt receipt;
        const litryn_editor_command type = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                            .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                            .target = shown,
                                            .text = "X",
                                            .length = 1};
        CHECK(execute(&d, type, &receipt) && receipt.status == LITRYN_OK &&
              receipt.update.committed && ready(d.session) && holds_text(&d, &typed, false));
        CHECK(step(&d, LITRYN_EDITOR_UNDO) && ready(d.session) && holds_text(&d, &empty, false));
        CHECK(step(&d, LITRYN_EDITOR_REDO) && ready(d.session) && holds_text(&d, &typed, false));
        CHECK(document_close(&d));
    }
    return true;
}

#include "test_space_cases.h"

/* Enter the payload at the actual page stop, including each spelling for
 * which the writer consumes a preceding explicit space. */
static bool words_after_spaces(void)
{
    bool passed = true;
    for (size_t i = 0; i < COUNT(continued_spaces); ++i)
    {
        /* The fixture's font covers a regional indicator as a supplementary
         * character. The byte-level cases keep the emoji too. */
        static const continued_space indicator = {"🇩\\space()", "🇩", "🇩 🇩", " 🇩", 12, 4, 8, 9};
        const continued_space *row =
            !strcmp(continued_spaces[i].payload, "😀") ? &indicator : &continued_spaces[i];
        const char *input = row->payload;
        const size_t pos = row->position;
        marked_text text = {.length = strlen(row->before), .from = pos, .to = pos};
        memcpy(text.bytes, row->before, text.length);
        const size_t end = row->post;
        marked_text after = {.length = strlen(row->after), .from = end, .to = end};
        memcpy(after.bytes, row->after, after.length);
        document d;
        CHECK(document_open(&d, &text));
        litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .typing = 1,
                                   .text = input,
                                   .length = strlen(input)};
        litryn_editor_receipt receipt;
        const bool ok = selected(&d, &c.target) && execute(&d, c, &receipt) &&
                        receipt.status == LITRYN_OK && receipt.update.committed &&
                        holds_text(&d, &after, false) && stands_at(&d, &after);
        if (!ok)
        {
            fprintf(stderr, "continued space case %zu at %zu in %s, expected %s\n", i, pos,
                    text.bytes, after.bytes);
            text_told(&d, "got");
            passed = false;
        }
        else
        {
            if (!strcmp(input, "t  t"))
            {
                static const char middle[] = "test t \\space()‹›";
                marked_text kept;
                CHECK(marked_read(middle, sizeof(middle) - 1, &kept) &&
                      step(&d, LITRYN_EDITOR_UNDO) && holds_text(&d, &kept, false));
            }
            CHECK(step(&d, LITRYN_EDITOR_UNDO) && holds_text(&d, &text, false));
        }
        CHECK(document_close(&d));
    }
    return passed;
}

/* At the end of Strong, Source keeps the byte just after the written
 * break. The page's caret is before the letter on its next line. */
static bool line_at_inline_end(void)
{
    static const char original[] = "\\marking{\\strong{A‹›}B}";
    static const char after[] = "\\marking{\\strong{A\\newline}‹›B}";
    static const char written[] = "\\marking{\\strong{A\\newline‹›}B}";
    marked_text text, page, source;
    document d;
    CHECK(marked_read(original, sizeof(original) - 1, &text) &&
          marked_read(after, sizeof(after) - 1, &page) &&
          marked_read(written, sizeof(written) - 1, &source) && document_open(&d, &text));
    litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = "\n",
                               .length = 1};
    litryn_editor_receipt receipt;
    CHECK(selected(&d, &c.target) && execute(&d, c, &receipt) && receipt.status == LITRYN_OK &&
          receipt.update.committed);
    const litryn_authored_edit_post_selection post = litryn_live_post(d.session->live);
    CHECK(post.start == sizeof(declared) - 1 + source.from && !post.length &&
          post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
    CHECK(holds_text(&d, &page, false) && stands_at(&d, &page) && shows_alone(&d, &page));
    size_t places[2];
    CHECK(stepped(&d, LITRYN_EDITOR_UNDO, &text, text.from, text.to) &&
          step_places(&d, LITRYN_EDITOR_REDO, places) && places[0] == source.from &&
          places[1] == source.to && holds_text(&d, &source, false) && stands_at(&d, &page) &&
          stepped(&d, LITRYN_EDITOR_UNDO, &text, text.from, text.to));
    return document_close(&d);
}

static bool page_stops(document *d, size_t start, bool *stops, size_t length)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(d->session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < 2 * geometry.count; ++i)
    {
        litryn_live_edit_target target;
        native_selection selection;
        if (target_of(d->session, i, i, &target) &&
            litryn_live_selection_get(d->session->live, target, &selection) == LITRYN_OK &&
            selection.source.start >= start && selection.source.start - start < length)
        {
            stops[selection.source.start - start] = true;
        }
    }
    return true;
}

/* Native stops of forwarded text are on whole scalars, escapes and hard breaks.
 * A visual edit there still takes text alone. */
static bool typed_boundaries(void)
{
    static const char marked[] = "\\marking{‹›é\\newline()🇩\\{b}";
    marked_text text;
    document d;
    litryn_live_edit_target caret;
    CHECK(marked_read(marked, sizeof(marked) - 1, &text));
    CHECK(document_open(&d, &text));
    CHECK(selected(&d, &caret));
    bool stops[20] = {0};
    CHECK(page_stops(&d, d.from, stops, COUNT(stops)));
    for (size_t i = 0; i < COUNT(stops); ++i)
    {
        CHECK(stops[i] == (i == 0 || i == 2 || i == 12 || i == 16 || i == 18 || i == 19));
    }

    static const struct
    {
        const char *bytes;
        size_t length;
    } invalid[] = {{"\1", 1},           {"\r", 1},   {"\xc0\xaf", 2},
                   {"\xed\xa0\x80", 3}, {"\xff", 1}, {"\0", 1}};

    for (size_t i = 0; i < COUNT(invalid); ++i)
    {
        const litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                         .target = caret,
                                         .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                         .typing = 1,
                                         .text = invalid[i].bytes,
                                         .length = invalid[i].length};
        litryn_editor_receipt receipt;
        CHECK(execute(&d, c, &receipt));
        CHECK(receipt.status == LITRYN_ERROR_INVALID_ARGUMENT && !receipt.update.committed &&
              !litryn_editor_session_history(d.session).steps && holds_text(&d, &text, false));
    }
    CHECK(document_close(&d));
    /* The two sources of this one visible space belong to different
     * Texts. Neither side in the middle grants another caret. */
    static const char shared[] = "Hello‹›⏎\\strong{ world}";
    bool places[16] = {0};
    CHECK(marked_read(shared, sizeof(shared) - 1, &text) && document_open(&d, &text) &&
          selected(&d, &caret) && page_stops(&d, sizeof(declared) - 1, places, COUNT(places)));
    for (size_t i = 5; i < COUNT(places); ++i)
    {
        CHECK(places[i] == (i == 5 || i == 15));
    }
    CHECK(document_close(&d));
    puts("PASS typing in forwarded text uses whole characters and commands and refuses invalid "
         "text");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(table_holds(LITRYN_TEST_ROOT "/tests/deleted_spaces.txt", 90, true));
    SESSION_CASE(table_holds(LITRYN_TEST_ROOT "/tests/edited_texts.txt", 90, false));
    SESSION_CASE(other_pastes_hold());
    SESSION_CASE(bodies_hold());
    SESSION_CASE(typed_over_itself());
    SESSION_CASE(reveal_empty_text());
    SESSION_CASE(typed_boundaries());
    SESSION_CASE(words_after_spaces());
    SESSION_CASE(line_at_inline_end());
    return passed;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    litryn_vector maths = {0};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &maths));
    session_native.math_font = (litryn_font_resource){.bytes = maths.data, .length = maths.length};
    session_native = worker_policy(true); /* As the worker keeps them, each checked anew. */
    const int result = run_case_lists(argc, argv, session_cases, NULL, &fonts);
    litryn_vector_destroy(&maths);
    session_families_close(faces);
    return result;
}
