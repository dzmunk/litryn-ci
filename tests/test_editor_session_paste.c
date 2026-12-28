/* Copied source through the editor session (EDITING "Copied source"): what a selection's copy
 * carries, pasted in the same and in another document, and what a clipboard that no copy wrote may
 * put in a document; and plain text with paragraph breaks (EDITING "Pasted text"). A selection is
 * marked `<<` and `>>`. */
#include "test_editor_session.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* The declarations a document of these tests has. */
static const char house[] =
    "\\let(accent: (r: 180, g: 40, b: 40))\n"
    "\\style(basic, font-family: \"Tinos\", font-size: 12pt)\n"
    "\\style(heavy, font-weight: 700)\n"
    "\\command(gap, inputs: (n: 1), subject: n, value: n * 4.5mm)\n"
    "\\command(shout, inputs: (n: 1), takes: inline){ return doc.strong{body = doc.forward(body)} "
    "}\n"
    "\\command(paint, returns: color){ return {r = 200, g = 10, b = 10} }\n"
    "\\artwork(stamp){\\rectangle(width: 0.3in, height: 0.1in, fill: accent)}\n"
    "\\artwork(ran){\\rectangle(width: 0.3in, height: 0.1in, fill: \\paint)}\n"
    "\\document(style: basic)\n";
/* The picture a document with those holds as dot.png. */
static litryn_vector picture;
/* A document with none of them. */
static const char bare[] = "\\style(basic, font-family: \"Tinos\", font-size: 12pt)\n"
                           "\\document(style: basic)\n";

static const char *const reason_names[] = {"NONE",    "UNASSIGNED", "DAMAGED", "DECLARATION",
                                           "LUA",     "FILE",       "COMMAND", "TARGET",
                                           "ADDRESS", "PLACE",      "PROBLEM"};

typedef struct opened
{
    litryn_editor_session *session;
    char source[8192];
    size_t head;     /* Where the text starts. */
    size_t ends[2];  /* The marked selection. */
    size_t problems; /* The document's as opened. */
    litryn_u64 sequence;
} opened;

/* The problems the document has, as the editor lists them. */
static size_t problems_of(litryn_editor_session *session)
{
    litryn_live_report report;
    litryn_editor_problem found[64];
    return litryn_editor_session_prepare(session, &report) == LITRYN_OK
               ? litryn_editor_session_problems_from(session, &report, 0, found, COUNT(found))
               : SIZE_MAX;
}

static bool run(opened *d, litryn_editor_command c, litryn_editor_receipt *receipt)
{
    c.sequence = ++d->sequence;
    c.revision = litryn_editor_session_state(d->session).revision;
    CHECK(litryn_editor_session_execute(d->session, &c, receipt) == LITRYN_OK);
    return true;
}

static bool open_text(test_allocator_state *memory, const char *declared, const char *marked,
                      bool trusted, opened *d)
{
    static const char wrapper[] = "\\paginate(t, width: 5in, height: 7in, margin: 0.5in){\n";
    *d = (opened){0};
    d->ends[0] = d->ends[1] = SIZE_MAX;
    size_t n = strlen(declared) + strlen(wrapper);
    CHECK(n + strlen(marked) + 4 < sizeof(d->source));
    memcpy(d->source, declared, strlen(declared));
    memcpy(d->source + strlen(declared), wrapper, strlen(wrapper));
    d->head = n;
    for (const char *p = marked; *p; ++p)
    {
        const bool opens = p[0] == '<' && p[1] == '<';
        if (opens || (p[0] == '>' && p[1] == '>'))
        {
            d->ends[!opens] = n;
            ++p;
            continue;
        }
        d->source[n++] = *p;
    }
    memcpy(d->source + n, "\n}\n", 4);
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), 4130, &policy,
                                                  d->source, strlen(d->source), NULL, 0, NULL,
                                                  &d->session) == LITRYN_OK);
    CHECK(declared != house ||
          litryn_editor_session_library_supply(d->session, "dot.png", picture.data,
                                               picture.length) == LITRYN_OK);
    litryn_editor_receipt receipt;
    CHECK(!trusted || (run(d, (litryn_editor_command){.kind = LITRYN_EDITOR_TRUST}, &receipt) &&
                       receipt.status == LITRYN_OK));
    if (!ready(d->session))
    {
        fprintf(stderr, "FAIL does not lay out:\n%s", d->source);
        return false;
    }
    d->problems = problems_of(d->session);
    return true;
}

/* The place one arrow key from the caret at source byte `at`. */
static bool key_from(litryn_editor_session *session, size_t at, litryn_native_edit_direction key,
                     litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    if (!byte_stop(session, at, out) ||
        litryn_editor_session_snapshot(session, &snap) != LITRYN_OK ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_move(snap.interaction, geometry.identity, out->anchor, key, 0, &hit) !=
            LITRYN_OK)
    {
        return false;
    }
    out->target = hit.stop.target;
    out->anchor = out->focus = hit.stop.id;
    return hit.outcome == LITRYN_NATIVE_EDIT_CARET;
}

/* The marked selection as the page sends it: the places clicks at its marks give, the last
 * before the brace closing its text, or for a displayed object the arrow key's to its edge. */
static bool selected(opened *d, litryn_live_edit_target *out)
{
    const size_t from = d->ends[0];
    const size_t to = d->ends[1];
    litryn_live_edit_target end = {0};
    bool ends = byte_stop(d->session, to, &end);
    for (size_t at = to; !ends && d->source[at - 1] == '}'; --at)
    {
        ends = byte_stop(d->session, at - 1, &end);
    }
    bool found = byte_stop(d->session, from, out) && ends;
    for (size_t k = 1; k < 4 && from < to && (!found || end.anchor == out->anchor); ++k)
    {
        found = key_from(d->session, from - k, LITRYN_NATIVE_EDIT_RIGHT, out) &&
                key_from(d->session, to + k, LITRYN_NATIVE_EDIT_LEFT, &end);
    }
    /* An empty text's one place, which no byte of it gives. */
    if (!found && from == to && caret_at(d->session, 0, out))
    {
        return true;
    }
    if (!found)
    {
        fprintf(stderr, "FAIL no caret at a mark of:\n%s", d->source + d->head);
        return false;
    }
    out->focus = end.anchor;
    return true;
}

typedef struct clipboard
{
    char text[4096];
    size_t length;
    litryn_vector source;
} clipboard;

static bool copy(opened *d, clipboard *out)
{
    litryn_live_edit_target target;
    CHECK(selected(d, &target));
    CHECK(litryn_vector_init(&out->source, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_editor_session_extract(d->session, target, out->text, sizeof(out->text),
                                        &out->length) == LITRYN_OK);
    CHECK(litryn_editor_session_copy_source(d->session, target, &out->source) == LITRYN_OK);
    return true;
}

static litryn_editor_command paste_of(const char *text, size_t length, const void *source,
                                      size_t source_length)
{
    return (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = text,
                                   .length = length,
                                   .source = source,
                                   .source_length = source_length};
}

/* The document's text after an edit, without its wrapper's closing line. */
static bool text_of(opened *d, char *out, size_t room)
{
    static const char closing[] = "\n}\n";
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(d->session, &length);
    CHECK(length >= d->head && length - d->head < room);
    length -= d->head;
    memcpy(out, bytes + d->head, length);
    const size_t n = sizeof(closing) - 1;
    length -= length >= n && !memcmp(out + length - n, closing, n) ? n : 0;
    out[length] = 0;
    return true;
}

typedef struct trip
{
    const char *from, *to; /* The document copied from and the one pasted in, each marked. */
    const char *expected;  /* Its text after the paste, `|` typed at the caret it leaves. */
    const char *why;       /* What of the source declined it, NULL for pasted source. */
    litryn_live_paste_reason reason;
    bool elsewhere; /* The document pasted in declares nothing. */
} trip;

static const trip trips[] = {
#include "editor_session_paste_trips.h"
};

static bool trips_land(bool show)
{
    bool ok = true;
    for (size_t i = 0; i < COUNT(trips); ++i)
    {
        test_allocator_state memory = {0};
        opened from;
        opened to;
        clipboard held = {0};
        litryn_live_edit_target target;
        litryn_editor_receipt receipt;
        char got[8192];
        char why[128] = "";
        CHECK(open_text(&memory, house, trips[i].from, true, &from) && copy(&from, &held));
        litryn_editor_session_destroy(from.session);
        CHECK(open_text(&memory, trips[i].elsewhere ? bare : house, trips[i].to,
                        !trips[i].elsewhere, &to) &&
              selected(&to, &target));
        litryn_editor_command c =
            paste_of(held.text, held.length, held.source.data, held.source.length);
        c.target = target;
        CHECK(run(&to, c, &receipt) && receipt.status == LITRYN_OK);
        const bool committed = receipt.update.committed;
        const litryn_live_paste paste = receipt.paste;
        /* It lays out and leaves a caret, where typing goes on; with nothing written, the
         * selection there was. */
        c = paste_of("|", 1, NULL, 0);
        c.target = target;
        CHECK((!committed || settled_selection(to.session, &c.target)) && run(&to, c, &receipt) &&
              receipt.status == LITRYN_OK && text_of(&to, got, sizeof(got)));
        if (problems_of(to.session) > to.problems)
        {
            fprintf(stderr, "FAIL trip %zu adds a problem\n", i);
            ok = false;
        }
        const char *source = held.source.data;
        if (paste.reason)
        {
            CHECK(paste.start + paste.length <= held.source.length && paste.length < sizeof(why));
            memcpy(why, source + paste.start, paste.length);
            why[paste.length] = 0;
        }
        const bool same = !strcmp(got, trips[i].expected) && paste.reason == trips[i].reason &&
                          !strcmp(why, trips[i].why ? trips[i].why : "");
        if (show || !same)
        {
            ok = show;
            fprintf(stderr,
                    "trip %zu: %s -> %s\n  carries  [%.*s]\n  got      [%s]\n  reason   %s "
                    "%u [%s]\n",
                    i, trips[i].from, trips[i].to, (int)held.source.length,
                    held.source.length ? source : "", got, reason_names[paste.reason],
                    paste.problem, why);
        }
        /* Each edit is one Undo step. */
        for (size_t k = committed ? 2 : 1; k; --k)
        {
            CHECK(run(&to, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
                  receipt.status == LITRYN_OK);
        }
        CHECK(bytes_are(to.session, to.source));
        litryn_vector_destroy(&held.source);
        litryn_editor_session_destroy(to.session);
        CHECK(!memory.live_count);
    }
    return ok;
}

/* Plain text pasted, or an Enter (NULL) pressed, at the mark: the document's text after it, `|`
 * typed at the caret it leaves. A line shows no space it begins with, so the caret stands after a
 * written one. */
static bool line_breaks_keep_the_caret(bool show)
{
    static const struct
    {
        const char *text, *to, *expected;
    } pastes[] = {
        {"x\n", "Alpha<<>> beta", "Alphax\\newline|\\space()beta"},
        {"\n", "Alpha<<>> beta", "Alpha\\newline|\\space()beta"},
        {"x\n", "Alpha <<>>beta", "Alpha x\\newline()|beta"},
        {"x\n", "\\strong{Alpha<<>>} beta", "\\strong{Alphax\\newline}|\\space()beta"},
        {"x\n", "Alpha<<>>\\strong{ beta}", "Alphax\\newline\\strong{|\\space()beta}"},
        {"x\n", "Alpha<<>>", "Alphax\\newline|"},
        {"x\n\ny", "Alpha<<>> beta", "Alphax\\newline\\newline()y| beta"},
        {"x\n\n", "Alpha<<>> beta", "Alphax\\newline\\newline|\\space()beta"},
        {NULL, "Alpha<<>> beta", "Alpha\n\n |beta"},
    };

    bool ok = true;
    for (size_t i = 0; i < COUNT(pastes); ++i)
    {
        test_allocator_state memory = {0};
        opened d;
        litryn_editor_receipt receipt;
        litryn_live_edit_target target;
        char got[8192] = "";
        CHECK(open_text(&memory, bare, pastes[i].to, false, &d) && selected(&d, &target));
        litryn_editor_command c =
            paste_of(pastes[i].text, pastes[i].text ? strlen(pastes[i].text) : 0, NULL, 0);
        c.action = pastes[i].text ? c.action : LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
        c.target = target;
        CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && receipt.update.committed);
        c = paste_of("|", 1, NULL, 0);
        const bool caret = settled_selection(d.session, &c.target);
        CHECK((!caret || (run(&d, c, &receipt) && receipt.status == LITRYN_OK)) &&
              text_of(&d, got, sizeof(got)));
        if (show || !caret || strcmp(got, pastes[i].expected) != 0)
        {
            ok = show;
            fprintf(stderr, "line break %zu: %s -> [%s]%s\n", i, pastes[i].to, got,
                    caret ? "" : ", no caret");
        }
        litryn_editor_session_destroy(d.session);
        CHECK(!memory.live_count);
    }
    return ok;
}

typedef struct crafted
{
    const char *source;
    size_t length;
    litryn_live_paste_reason reason;
    unsigned problem;
    const char *why;
} crafted;

#define C(s) s, sizeof(s) - 1

static const crafted hostile[] = {
#include "editor_session_paste_hostile.h"
};

/* Source no copy of this document wrote, behind harmless text: the text is pasted, nothing the
 * source asked for happens, and the reason is named. */
static bool hostile_source_is_plain_text(bool show)
{
    static const char text[] = "harmless";
    bool ok = true;
    test_allocator_state memory = {0};
    opened d;
    CHECK(open_text(&memory, house, "\\heading(place){Opening}\n\nOne<<>> two", true, &d));
    for (size_t i = 0; i < COUNT(hostile); ++i)
    {
        litryn_editor_receipt receipt;
        litryn_live_edit_target target;
        char got[8192];
        CHECK(ready(d.session) && selected(&d, &target));
        litryn_editor_command c =
            paste_of(text, strlen(text), hostile[i].source, hostile[i].length);
        c.target = target;
        CHECK(run(&d, c, &receipt));
        CHECK(receipt.status == LITRYN_OK && text_of(&d, got, sizeof(got)));
        const litryn_live_paste paste = receipt.paste;
        char why[128] = "";
        CHECK(paste.start + paste.length <= hostile[i].length && paste.length < sizeof(why));
        memcpy(why, hostile[i].source + paste.start, paste.length);
        const bool plain = !strcmp(got, "\\heading(place){Opening}\n\nOneharmless two");
        if (show || !plain || paste.reason != hostile[i].reason ||
            paste.problem != hostile[i].problem || strcmp(why, hostile[i].why) != 0)
        {
            ok = show;
            fprintf(stderr, "hostile %zu: %.60s\n  %s\n  reason   %s %u [%s]\n", i,
                    hostile[i].source, plain ? "plain" : got, reason_names[paste.reason],
                    paste.problem, why);
        }
        CHECK(litryn_editor_session_trusted(d.session));
        CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
              receipt.status == LITRYN_OK && bytes_are(d.session, d.source));
    }
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count);
    return ok;
}

/* A multi-page selection carries its full source both ways. A proposal is still checked
 * to its last byte, and a paste commits in one reversible step. */
static bool long_copy_and_paste(void)
{
    static const char line[] = "The road runs beside the water and bends west at the bridge. ";
    const size_t count = 1150;
    const size_t length = count * (sizeof(line) - 1) - 1;
    const size_t whole = length + 9;
    char *source = malloc(whole + 1);
    CHECK(source);
    memcpy(source, "\\strong{", 8);
    for (size_t i = 0; i < count; ++i)
    {
        memcpy(source + 8 + i * (sizeof(line) - 1), line, sizeof(line) - 1);
    }
    source[whole - 1] = '}';
    source[whole] = '\0';

    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt;
    litryn_live_edit_target first, last;
    CHECK(open_text(&memory, bare, "One<<>> two", false, &d) && selected(&d, &first));
    litryn_editor_command c = paste_of(source + 8, length, source, whole);
    c.target = first;
    CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && receipt.paste.used &&
          receipt.update.committed && ready(d.session));
    size_t size;
    const unsigned char *bytes = litryn_editor_session_bytes(d.session, &size);
    const size_t at = d.ends[0];
    CHECK(size == strlen(d.source) + whole && !memcmp(bytes, d.source, at) &&
          !memcmp(bytes + at, source, whole) &&
          !memcmp(bytes + at + whole, d.source + at, strlen(d.source) - at));

    CHECK(byte_stop(d.session, at + 8, &first) && byte_stop(d.session, at + whole - 1, &last));
    first.focus = last.anchor;
    litryn_vector copied;
    CHECK(litryn_vector_init(&copied, test_allocator_make(&memory), 1, 1) == LITRYN_OK);
    CHECK(litryn_editor_session_copy_source(d.session, first, &copied) == LITRYN_OK &&
          copied.length == whole && !memcmp(copied.data, source, whole));
    litryn_vector_destroy(&copied);
    CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
          receipt.status == LITRYN_OK && ready(d.session) && bytes_are(d.session, d.source) &&
          selected(&d, &first));

    source[whole - 1] = '\0';
    c = paste_of(NULL, 0, source, whole);
    c.target = first;
    CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && !receipt.update.committed &&
          receipt.paste.reason == LITRYN_LIVE_PASTE_DAMAGED && bytes_are(d.session, d.source));
    free(source);
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count);
    return true;
}

/* Different text arriving at a caret before its next frame. One command with the bytes
 * of three insertions, the same source and caret at each Undo and Redo as after one. */
static bool check_insertions(size_t through)
{
    static const char text[] = "abécdone";
    static const char *const results[] = {"One two", "Onea two", "Oneabéc two", "Oneabécdone two"};
    litryn_live_input_end cuts[] = {{1, 0}, {5, 0}};
    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt;
    litryn_editor_command c = paste_of(text, sizeof(text) - 1, NULL, 0);
    CHECK(open_text(&memory, bare, "One<<>> two", false, &d) && selected(&d, &c.target));
    c.revision = litryn_editor_session_state(d.session).revision;
    c.sequence = ++d.sequence;
    c.cuts = cuts;
    c.repeats = 2;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && receipt.repeated == 2 &&
          receipt.update.revision == c.revision + 1);
    CHECK(receipt.input_trial_bytes == sizeof(text) - 1);
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK && receipt.replayed &&
          receipt.repeated == 2);
    cuts[0].text = 2;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    cuts[0].text = 1;
    CHECK(litryn_editor_session_history(d.session).steps == 3);
    for (size_t step = 0; step <= through; ++step)
    {
        if (step)
        {
            const litryn_editor_command_kind action =
                step <= 3 ? LITRYN_EDITOR_UNDO : LITRYN_EDITOR_REDO;
            CHECK(run(&d, (litryn_editor_command){.kind = action}, &receipt) &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
        }
        const size_t index = step < 3 ? 3 - step : step - 3;
        char after[128];
        litryn_live_edit_target caret;
        CHECK(settled_selection(d.session, &caret) && text_of(&d, after, sizeof(after)) &&
              !strcmp(after, results[index]) && caret.anchor == caret.focus);
        if (step == through)
        {
            /* The stops either side of a join can have distinct ids. Type at
             * the actual caret without deriving a replacement from the source. */
            c = paste_of("|", 1, NULL, 0);
            c.target = caret;
            CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK &&
                  text_of(&d, after, sizeof(after)));
            const size_t at = strlen(results[index]) - strlen(" two");
            CHECK(!memcmp(after, results[index], at) && !strcmp(after + at, "| two"));
        }
    }
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count);
    return true;
}

static bool separate_insertions(void)
{
    for (size_t through = 0; through <= 6; ++through)
    {
        CHECK(check_insertions(through));
    }
    return true;
}

/* Every offered byte belongs to one input. Invalid offsets have no effect,
 * and the first unsafe fragment leaves the rest in the client's hands. */
static bool input_boundaries(void)
{
    static const char text[] = "ABéDone", source[] = "ABé\\lua{error('no')}";
    litryn_live_input_end ends[] = {{1, 1}, {4, 4}};
    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt;
    litryn_editor_command c = paste_of(text, sizeof(text) - 1, source, sizeof(source) - 1);
    CHECK(open_text(&memory, bare, "One<<>> two", false, &d) && selected(&d, &c.target));
    c.revision = litryn_editor_session_state(d.session).revision;
    c.repeats = 2;
    c.cuts = ends;
    static const litryn_live_input_end bad[] = {
        {0, 4},        {1, 4}, {3, 4}, {sizeof(text) - 1, 4},
        {SIZE_MAX, 4}, {4, 0}, {4, 1}, {4, sizeof(source) - 1},
        {4, SIZE_MAX}};
    for (size_t i = 0; i < COUNT(bad); ++i)
    {
        c.sequence = ++d.sequence;
        ends[1] = bad[i];
        CHECK(litryn_editor_session_execute(d.session, &c, &receipt) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(bytes_are(d.session, d.source) && !litryn_editor_session_history(d.session).steps);
    ends[1] = (litryn_live_input_end){4, 4};
    c.sequence = ++d.sequence;
    char after[128];
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.repeated == 1 && receipt.update.committed &&
          litryn_editor_session_history(d.session).steps == 2 &&
          text_of(&d, after, sizeof(after)) && !strcmp(after, "OneABé two"));
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK && receipt.replayed &&
          receipt.repeated == 1);
    ends[0].source = 2;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
          receipt.status == LITRYN_OK && text_of(&d, after, sizeof(after)) &&
          !strcmp(after, "OneA two"));
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Each intermediate caret must be the same one as for an independent input.
 * A grapheme without a stop cannot take the next paste. A line or paragraph
 * break can change which side the step returns to on Undo. */
static bool separate_at_edges(void)
{
    static const struct
    {
        const char *place, *first, *next, *after;
    } cases[] = {
        {"One<<>>", "x\u00ad", "y", "Onex\u00ad"},
        {"\\strong{One<<>>} two", "x \u00ad", "y", "\\strong{Onex \u00ad} two"},
        {"One<<>>", "x\u2060", "y", "Onex\u2060"},
        {"On<<>>e", "a", "b\n", "Onae"},
        {"On<<>>e", "a", "b\u2029", "Onae"},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        opened d;
        test_allocator_state memory = {0};
        char text[64], after[128];
        snprintf(text, sizeof(text), "%s%s", cases[i].first, cases[i].next);
        const litryn_live_input_end cut = {strlen(cases[i].first), 0};
        litryn_editor_command c = paste_of(text, strlen(text), NULL, 0);
        c.cuts = &cut;
        c.repeats = 1;
        CHECK(open_text(&memory, bare, cases[i].place, false, &d) && selected(&d, &c.target));
        litryn_editor_receipt receipt;
        CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && receipt.update.committed &&
              text_of(&d, after, sizeof(after)));
        if (receipt.repeated || strcmp(after, cases[i].after))
        {
            fprintf(stderr, "Separate input at edge %zu, took %u more, wrote <%s>\n", i,
                    receipt.repeated, after);
            return false;
        }
        CHECK(litryn_editor_session_history(d.session).steps == 1);
        litryn_editor_session_destroy(d.session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* The source carried by each event must stand alone. A later damaged or active
 * fragment cannot take part in the first paste even where the joint text parses. */
static bool offered_copies(void)
{
    static const char *const text[] = {"North wind", "East\u2029West", "South!"};
    static const char *const source[] = {"\\strong{North} wind", "\\emph{East}\n\nWest", "South!"};
    for (unsigned test = 0; test < 5; ++test)
    {
        const bool rich = test != 0;
        const bool accepted = test < 3;
        const char *first = test == 0 ? text[1] : text[0];
        const char *second = test == 0 ? "High\u2029Hill" : test == 2 ? text[1] : text[2];
        const char *one = test == 0 ? "" : test == 1 ? first : source[0];
        const char *two = test == 0   ? ""
                          : test == 1 ? second
                          : test == 2 ? source[1]
                          : test == 3 ? "\\lua{error('no')}"
                                      : "\\emph{broken";
        char combined[256], carried[256], after[256];
        snprintf(combined, sizeof(combined), "%s%s", first, second);
        snprintf(carried, sizeof(carried), "%s%s", one, two);
        test_allocator_state memory = {0};
        opened d;
        litryn_editor_receipt receipt;
        litryn_editor_command c =
            paste_of(combined, strlen(combined), rich ? carried : NULL, strlen(carried));
        CHECK(open_text(&memory, bare, "One<<>> two", false, &d) && selected(&d, &c.target));
        litryn_live_input_end cut = {strlen(first), strlen(one)};
        c.cuts = &cut;
        c.repeats = 1;
        CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(text_of(&d, after, sizeof(after)));
        if (receipt.repeated != (unsigned)accepted)
        {
            fprintf(stderr, "offered copies %u: took %u more, wrote <%s>\n", test, receipt.repeated,
                    after);
            return false;
        }
        const char *whole = test == 0   ? "OneEast\n\nWestHigh\n\nHill two"
                            : test == 1 ? "OneNorth windSouth! two"
                            : test == 2 ? "One\\strong{North} wind\\emph{East}\n\nWest two"
                                        : "One\\strong{North} wind two";
        CHECK(!strcmp(after, whole));
        CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
              receipt.status == LITRYN_OK && text_of(&d, after, sizeof(after)));
        const char *part = test == 0   ? "OneEast\n\nWest two"
                           : test == 1 ? "OneNorth wind two"
                           : test == 2 ? "One\\strong{North} wind two"
                                       : "One two";
        CHECK(!strcmp(after, part));
        litryn_editor_session_destroy(d.session);
        CHECK(!memory.live_count);
    }
    return true;
}

/* The same paste sent again and with other source. */
static bool paste_replay(void)
{
    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt;
    litryn_live_edit_target target;
    CHECK(open_text(&memory, house, "One<<>> two", true, &d) && selected(&d, &target));
    litryn_editor_command c = paste_of("x", 1, "\\strong{x}", 10);
    c.target = target;
    c.sequence = ++d.sequence;
    c.revision = litryn_editor_session_state(d.session).revision;
    litryn_editor_receipt again;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.paste.used && receipt.update.committed);
    CHECK(litryn_editor_session_execute(d.session, &c, &again) == LITRYN_OK && again.replayed &&
          again.update.revision == receipt.update.revision && again.paste.used);
    c.source = "\\emph{x}";
    c.source_length = 8;
    CHECK(litryn_editor_session_execute(d.session, &c, &again) == LITRYN_ERROR_REVISION_MISMATCH);
    /* Source with no text beside it, declined: nothing is written, and the selection stays. */
    CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
          ready(d.session) && selected(&d, &target));
    c = paste_of(NULL, 0, "\\unknown", 8);
    c.target = target;
    CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && !receipt.update.committed &&
          receipt.paste.reason == LITRYN_LIVE_PASTE_COMMAND && bytes_are(d.session, d.source));
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count);
    return true;
}

#define PARAGRAPH "\xE2\x80\xA9"

static const litryn_editor_typing_format bold = {.kind = LITRYN_EDITOR_TYPING_MARK,
                                                 .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
                                                 .on = true};

/* Plain text pasted, as the page sends it: a line feed for a line break, U+2029 for a line's end
 * (tests/native_input.mjs has what of the clipboard becomes which). */
typedef struct plain_text
{
    const litryn_editor_typing_format *chosen; /* At the caret before it, or NULL. */
    const char *to;                            /* The document pasted in, marked. */
    const char *text;
    const char *expected; /* Its text after the paste, `|` typed at the caret it leaves. */
} plain_text;

/* Word's text of two paragraphs parted by a page break, a manual line break in the first. */
#define WORDS "One\ntwo" PARAGRAPH PARAGRAPH "Three"
/* A page's text in a browser: a blank line between its paragraphs, one of them blank. */
#define PAGE "One." PARAGRAPH PARAGRAPH "Two. " PARAGRAPH " " PARAGRAPH PARAGRAPH "Three." PARAGRAPH

static const plain_text plain[] = {
    {NULL, "Four <<>>five.", WORDS, "Four One\\newline()two\n\nThree|five."},
    {NULL, "<<>>\\blankline", WORDS, "One\\newline()two\n\nThree|"},
    {NULL, "\\list{\n\\item{Four<<>>}\n}", WORDS,
     "\\list{\n\\item{FourOne\\newline()two}\n\\item{Three|}\n}"},
    {NULL, "\\table{\\row{<<Four>> | five}}", WORDS,
     "\\table{\\row{One\\newline()two\\newline()Three\\| | five}}"},
    {NULL, "Four<<>>\n\nFive", PAGE, "FourOne.\n\nTwo.\n\nThree.\n\n|\n\nFive"},
    {&bold, "One <<>>two", "A" PARAGRAPH "B", "One \\strong{A}\n\n\\strong{B|}two"},
    /* A paste starting inside a listing brings the text after the selection
     * into the listing when that text is plain. The caret precedes it. */
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "A" PARAGRAPH "B",
     "\\verbatim{\n  startA\n  B|there.\n}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "A" PARAGRAPH,
     "\\verbatim{\n  startA\n  |there.\n}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "}",
     "\\verbatim[[\n  start}|there.\n]]"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "}]]",
     "\\verbatim[=[\n  start}]]|there.\n]=]"},
    {NULL, "\\verbatim[=[\nstart<< end\n]=]\n\nTill >>there.", "]=]",
     "\\verbatim[==[\nstart]=]|there.\n]==]"},
    {NULL, "\\verbatim{\nstart<< end\n}\n\nTill >>\\strong{there}.", "A" PARAGRAPH,
     "\\verbatim{\nstartA\n|\n}\n\n\\strong{there}."},
    {NULL, "\\verbatim{\nstart<< end\n}\n\nTill >>\\strong{there}.", "}",
     "\\verbatim[[\nstart}|\n]]\n\n\\strong{there}."},
    {NULL, "\\verbatim{start<< end}\n\nTill >>\\strong{there}.", "A" PARAGRAPH,
     "\\verbatim{\nstartA\n|\n}\n\n\\strong{there}."},
    {NULL, "\\verbatim{\n\tstart<< end\n}\n\nTill >>there.", PARAGRAPH PARAGRAPH,
     "\\verbatim{\n\tstart\n\n\t|there.\n}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "} ]]" PARAGRAPH "B" PARAGRAPH,
     "\\verbatim[=[\n  start} ]]\n  B\n  |there.\n]=]"},
    {NULL, "\\verbatim[[\nstart]<< end\n]]\n\nTill >>there.", "]",
     "\\verbatim[=[\nstart]]|there.\n]=]"},
    {NULL, "\\verbatim{\nstart<< end\n}\n\nTill >>there.", "\\a {b} -- [ ]",
     "\\verbatim{\nstart\\a {b} -- [ ]|there.\n}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\n\\verbatim{\n\tTill >>there.\n\t  next\n}",
     "A" PARAGRAPH "B", "\\verbatim{\n  startA\n  B|there.\n    next\n}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there \\} later.", "A" PARAGRAPH,
     "\\verbatim[[\n  startA\n  |there } later.\n]]"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.\\newline()Then.", "A" PARAGRAPH,
     "\\verbatim{\n  startA\n  |there.\n  Then.\n}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>\\strong{there}.", "}]]" PARAGRAPH,
     "\\verbatim[=[\n  start}]]\n  |\n]=]\n\n\\strong{there}."},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>\\strong{there}.", "A" PARAGRAPH PARAGRAPH,
     "\\verbatim{\n  startA\n\n  |\n}\n\n\\strong{there}."},
    {NULL, "\\verbatim{\n  start\n  <<end\n}\n\nTill >>there.", "\n",
     "\\verbatim{\n  start\n\n  |there.\n}"},
    {NULL, "\\verbatim{\n  start<< end\n  }\n\nTill >>there.", "} ]]" PARAGRAPH,
     "\\verbatim[=[\n  start} ]]\n  |there.\n  ]=]"},
    {NULL, "\\verbatim{\r\n  start<< end\r\n  }\r\n\r\nTill >>there.", "} ]]" PARAGRAPH,
     "\\verbatim[=[\r\n  start} ]]\n  |there.\r\n  ]=]"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>\\strong{there}.", "\n",
     "\\verbatim{\n  start\n  |\n}\n\n\\strong{there}."},
    /* A paragraph break on its own acts as Enter, even across a listing's end. */
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>\\strong{there}.", PARAGRAPH,
     "\\verbatim{\n  start\n}\n\n\\strong{|there}."},
    {NULL, "\\verbatim{\n  tête<< end\n}\n\nTill >>there.", "élan" PARAGRAPH,
     "\\verbatim{\n  têteélan\n  |there.\n}"},
    {NULL, "\\verbatim{start<< end}\n\nTill >>there.", PARAGRAPH "A",
     "\\verbatim{start\nA|there.}"},
    {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "\t -- #} \\" PARAGRAPH,
     "\\verbatim[[\n  start\t -- #} \\\n  |there.\n]]"},
    {NULL, "\\verbatim{\n  start<<>> end\n  after\n}", "A" PARAGRAPH "B",
     "\\verbatim{\n  startA\n  B| end\n  after\n}"},
    /* Code and literal text in EDITOR_GUIDE. The inline code moves as it shows. */
    {NULL,
     "  \\verbatim{\n    en<<d\n  }\n\nA level-one >>group can hold double brackets: "
     "\\verb[=[t[i[j]]]=].",
     "}" PARAGRAPH "my ",
     "  \\verbatim[=[\n    en}\n    my |group can hold double brackets: t[i[j]].\n  ]=]"},
    /* The text the selection shows already: nothing is written, and it stays selected. */
    {NULL, "<<One\n\ntwo>>", "One" PARAGRAPH "two", "|"},
};

/* The text stands in the document as a cold one of the same bytes shows it, in one Undo step. */
static bool plain_text_lands(const plain_text *t, const char *declared, bool show)
{
    test_allocator_state memory = {0};
    opened d;
    litryn_live_edit_target target;
    litryn_editor_receipt receipt;
    litryn_live_report report;
    char got[8192];
    char pasted[8192];
    CHECK(open_text(&memory, declared, t->to, false, &d) && selected(&d, &target));
    litryn_editor_command c = paste_of(t->text, strlen(t->text), NULL, 0);
    c.formats = t->chosen;
    c.format_count = t->chosen != NULL;
    c.target = target;
    CHECK(run(&d, c, &receipt));
    if (receipt.status != LITRYN_OK)
    {
        fprintf(stderr, "pasting [%s] in [%s] gave status %d refusal %u\n", t->text, t->to,
                (int)receipt.status, receipt.edit_refusal);
    }
    CHECK(receipt.status == LITRYN_OK && text_of(&d, pasted, sizeof(pasted)));
    const bool committed = receipt.update.committed;
    CHECK(!committed || (litryn_editor_session_prepare(d.session, &report) == LITRYN_OK &&
                         equals_cold(d.session, &report) && settled_selection(d.session, &target)));
    c = paste_of("|", 1, NULL, 0);
    c.target = target;
    CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK && text_of(&d, got, sizeof(got)));
    const bool same = !strcmp(got, t->expected);
    if (show || !same)
    {
        fprintf(stderr, "plain text -> %s\n  got      [%s]\n", t->to, got);
    }
    const litryn_editor_command undo = {.kind = LITRYN_EDITOR_UNDO};
    CHECK(run(&d, undo, &receipt) && receipt.status == LITRYN_OK && text_of(&d, got, sizeof(got)) &&
          !strcmp(got, pasted));
    CHECK(!committed || (run(&d, undo, &receipt) && receipt.status == LITRYN_OK));
    CHECK(bytes_are(d.session, d.source));
    CHECK(!committed ||
          (run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_REDO}, &receipt) &&
           receipt.status == LITRYN_OK && text_of(&d, got, sizeof(got)) && !strcmp(got, pasted) &&
           litryn_editor_session_prepare(d.session, &report) == LITRYN_OK &&
           equals_cold(d.session, &report)));
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count);
    return same;
}

/* Each allocation of a paste failing in turn. No failed attempt leaves
 * source changes, history or a different target for the next one. */
static bool paste_fails_whole(const char *which, const char *place, litryn_editor_command c,
                              const char *expected)
{
    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt = {0};
    char got[8192];
    size_t failed = 0;
    CHECK(open_text(&memory, bare, place, false, &d) && selected(&d, &c.target));
    c.revision = litryn_editor_session_state(d.session).revision;
    for (bool done = false; !done; failed += !done)
    {
        const size_t failing = memory.attempts + failed + 1;
        memory.fail_on_attempt = failing;
        c.sequence = ++d.sequence;
        const litryn_result r = litryn_editor_session_execute(d.session, &c, &receipt);
        const bool reached = memory.attempts >= failing;
        memory.fail_on_attempt = 0;
        done = r == LITRYN_OK && receipt.status == LITRYN_OK;
        CHECK(done || (reached && !litryn_editor_session_history(d.session).steps &&
                       bytes_are(d.session, d.source) &&
                       litryn_editor_session_state(d.session).revision == c.revision));
    }
    CHECK(failed > 100 && text_of(&d, got, sizeof(got)) && !strcmp(got, expected));
    CHECK(receipt.update.committed && receipt.repeated == c.repeats &&
          litryn_editor_session_history(d.session).steps == 1 + c.repeats);
    CHECK(!c.source_length ||
          (receipt.paste.used && receipt.paste.reason == LITRYN_LIVE_PASTE_NONE));
    const litryn_u64 revision = receipt.update.revision;
    CHECK(litryn_editor_session_execute(d.session, &c, &receipt) == LITRYN_OK && receipt.replayed &&
          receipt.paste.used == (c.source_length != 0) && receipt.repeated == c.repeats &&
          receipt.update.revision == revision);
    for (unsigned i = 0; i <= c.repeats; ++i)
    {
        CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    CHECK(bytes_are(d.session, d.source));
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS %s paste: %zu allocations failing in turn, nothing written\n", which, failed);
    return true;
}

static bool failed_pastes(void)
{
    static const char heading[] = "\\heading{<<>>One} two";
    static const char text[] = PARAGRAPH "A" PARAGRAPH PARAGRAPH "B\nC" PARAGRAPH;
    static const char items[] = "\\list{\\item{\\strong{A}}\\item{\\format(heavy){B \\emph{C}}}}";
    static const char label[] = "A" PARAGRAPH "\\lua{x}\tB C";
    litryn_editor_command with_format = paste_of(text, sizeof(text) - 1, NULL, 0);
    with_format.formats = &bold;
    with_format.format_count = 1;
    CHECK(paste_fails_whole(
        "plain", heading, with_format,
        "\\blankline\n\n\\heading{A}\n\n\\heading{B\\newline()C}\n\n\\heading{One} two"));
    CHECK(paste_fails_whole("rich", heading,
                            paste_of(label, sizeof(label) - 1, items, sizeof(items) - 1),
                            "\\heading{\\strong{A}\\newline\\\\lua\\{x\\} B \\emph{C}One} two"));

    static const plain_text listings[] = {
        {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "}]]" PARAGRAPH "B" PARAGRAPH,
         "\\verbatim[=[\n  start}]]\n  B\n  there.\n]=]"},
        {NULL, "\\verbatim{start<< end}\n\nTill >>\\strong{there}.", "}]]" PARAGRAPH,
         "\\verbatim[=[\nstart}]]\n\n]=]\n\n\\strong{there}."},
    };
    for (size_t i = 0; i < COUNT(listings); ++i)
    {
        const plain_text *t = &listings[i];
        CHECK(paste_fails_whole("listing", t->to, paste_of(t->text, strlen(t->text), NULL, 0),
                                t->expected));
    }

    static const char both[] = "North windEast" PARAGRAPH "West";
    static const char source[] = "\\strong{North} wind\\emph{East}\n\nWest";
    const litryn_live_input_end cut = {sizeof("North wind") - 1,
                                       sizeof("\\strong{North} wind") - 1};
    litryn_editor_command offered = paste_of(both, sizeof(both) - 1, source, sizeof(source) - 1);
    offered.cuts = &cut;
    offered.repeats = 1;
    return paste_fails_whole("consecutive", "One<<>> two", offered,
                             "One\\strong{North} wind\\emph{East}\n\nWest two");
}

static bool plain_texts_land(bool show)
{
    bool ok = true;
    for (size_t i = 0; i < COUNT(plain); ++i)
    {
        ok = plain_text_lands(&plain[i], bare, show) && ok;
    }
    /* The first line sets CRLF for the new lines. Keep existing line feeds around the
     * text and take the listing's indentation along on either side of its end. */
    static const plain_text code[] = {
        {NULL, "\\verbatim{start<< end}\r\n\r\nTill >>\\strong{there}.", "A" PARAGRAPH,
         "\\verbatim{\r\nstartA\r\n|\r\n}\r\n\r\n\\strong{there}."},
        {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.", "A" PARAGRAPH "B",
         "\\verbatim{\n  startA\r\n  B|there.\n}"},
        {NULL, "\\verbatim{start<< end}\r\n\r\nTill >>there.\\newline()Then.", "A" PARAGRAPH,
         "\\verbatim{startA\r\n|there.\r\nThen.}"},
        {NULL, "\\verbatim{\n  start<< end\n}\n\nTill >>there.\\newline()Then.", "A" PARAGRAPH,
         "\\verbatim{\n  startA\r\n  |there.\r\n  Then.\n}"},
        {NULL, "\\verbatim{\n  start<<>> end\n  after\n}", "A" PARAGRAPH "B",
         "\\verbatim{\n  startA\r\n  B| end\n  after\n}"},
        {NULL, "\\verbatim{start<<>>}", "A" PARAGRAPH, "\\verbatim{\r\nstartA\r\n|\r\n}"},
    };
    char crlf[sizeof(bare) + 2] = "\r\n";
    memcpy(crlf + 2, bare, sizeof(bare));
    for (size_t i = 0; i < COUNT(code); ++i)
    {
        ok = plain_text_lands(&code[i], crlf, show) && ok;
    }
    return ok;
}

/* What one document's selection is as plain text, and what that writes in another without the
 * source beside it: the same paragraphs and the same lines in them. */
typedef struct copied_text
{
    const char *from, *text;
    const char *to, *expected; /* As in plain_text. */
} copied_text;

#define LISTING "\\verbatim{\n<<if a\n\n  b\nend>>\n}"

static const copied_text copied[] = {
    {"<<One\\newline()two\n\n\\heading{Three}\n\nFour>>",
     "One\ntwo" PARAGRAPH "Three" PARAGRAPH "Four", "Five <<>>six.",
     "Five One\\newline()two\n\nThree\n\nFour|six."},
    /* What parts paragraphs is one break, so an empty one between them does not come along. */
    {"<<One\n\n\\blankline\n\nTwo>>", "One" PARAGRAPH PARAGRAPH "Two", "Three<<>>",
     "ThreeOne\n\nTwo|"},
    {LISTING, "if a" PARAGRAPH PARAGRAPH "  b" PARAGRAPH "end", "\\verbatim{\nstart<<>>\n}",
     "\\verbatim{\nstartif a\n\n  b\nend|\n}"},
    {LISTING, "if a" PARAGRAPH PARAGRAPH "  b" PARAGRAPH "end", "Then<<>>",
     "Thenif a\n\n\\space\\space()b\n\nend|"},
    {"<<One\\newline()two\n\nThree>>", "One\ntwo" PARAGRAPH "Three", "\\verbatim{\nstart<<>>\n}",
     "\\verbatim{\nstartOne\ntwo\nThree|\n}"},
    {"\\list{\\item{<<One}\\item{Two>>}}", "One" PARAGRAPH "\xE2\x80\xA2\tTwo",
     "\\list{\\item{Then<<>>}}", "\\list{\\item{ThenOne}\n\\item{\xE2\x80\xA2 Two|}}"},
    {"\\table{\\row{<<One | Two>>}\\row{Three | Four}}", "One" PARAGRAPH "Two", "Then<<>>",
     "ThenOne\n\nTwo|"},
};

static bool copied_text_lands(const copied_text *t, bool show)
{
    test_allocator_state memory = {0};
    opened d;
    clipboard held = {0};
    CHECK(open_text(&memory, bare, t->from, false, &d) && copy(&d, &held));
    litryn_vector_destroy(&held.source);
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count && held.length < sizeof(held.text));
    held.text[held.length] = 0;
    const bool same = !strcmp(held.text, t->text);
    if (show || !same)
    {
        fprintf(stderr, "copied %s\n  text     [%s]\n", t->from, held.text);
    }
    const plain_text pasted = {NULL, t->to, held.text, t->expected};
    return plain_text_lands(&pasted, bare, show) && same;
}

static bool copied_texts_land(bool show)
{
    bool ok = true;
    for (size_t i = 0; i < COUNT(copied); ++i)
    {
        ok = copied_text_lands(&copied[i], show) && ok;
    }
    return ok;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_vector stix = {0};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/png/rgba8.png", &picture));
    const bool show = argc == 2 && !strcmp(argv[1], "--show");
    const bool parts[] = {
        separate_insertions(), offered_copies(),       input_boundaries(),
        separate_at_edges(),   trips_land(show),       line_breaks_keep_the_caret(show),
        long_copy_and_paste(), paste_replay(),         hostile_source_is_plain_text(show),
        failed_pastes(),       plain_texts_land(show), copied_texts_land(show)};
    bool passed = true;
    for (size_t i = 0; i < COUNT(parts); ++i)
    {
        passed = passed && parts[i];
    }
    litryn_vector_destroy(&picture);
    litryn_vector_destroy(&stix);
    litryn_font_opentype_destroy(session_native.fonts);
    if (passed)
    {
        puts("copied source: trips, hostile source, long copy and replay passed; plain text, also "
             "as "
             "copied, passed");
    }
    return passed ? 0 : 1;
}
