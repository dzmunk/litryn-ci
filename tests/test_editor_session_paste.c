/* Copied source through the editor session (EDITING "Copied source"): what a selection's copy
 * carries, pasted in the same and in another document, and what a clipboard that no copy wrote may
 * put in a document; and plain text with paragraph breaks (EDITING "Pasted text"). A selection is
 * marked `<<` and `>>`. */
#include "edit_fragment.h"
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

static const char *const reason_names[] = {"NONE",    "LIMIT", "DAMAGED", "DECLARATION",
                                           "LUA",     "FILE",  "COMMAND", "TARGET",
                                           "ADDRESS", "PLACE", "PROBLEM"};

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

/* A source over the bound, and the same paste sent again and with other source. */
static bool bounds_and_replay(void)
{
    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt;
    litryn_live_edit_target target;
    char *large = malloc(LITRYN_FRAGMENT_BYTES + 32);
    CHECK(large);
    memset(large, 'a', LITRYN_FRAGMENT_BYTES + 32);
    memcpy(large, "\\strong{x}", 10);
    CHECK(open_text(&memory, house, "One<<>> two", true, &d) && selected(&d, &target));
    litryn_editor_command c = paste_of("b", 1, large, LITRYN_FRAGMENT_BYTES + 1);
    c.target = target;
    CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK &&
          receipt.paste.reason == LITRYN_LIVE_PASTE_LIMIT);
    CHECK(run(&d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
          ready(d.session) && selected(&d, &target));
    c = paste_of("x", 1, "\\strong{x}", 10);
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
    free(large);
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
    /* The text the selection shows already: nothing is written, and it stays selected. */
    {NULL, "<<One\n\ntwo>>", "One" PARAGRAPH "two", "|"},
};

/* The text stands in the document as a cold one of the same bytes shows it, in one Undo step. */
static bool plain_text_lands(const plain_text *t, bool show)
{
    test_allocator_state memory = {0};
    opened d;
    litryn_live_edit_target target;
    litryn_editor_receipt receipt;
    litryn_live_report report;
    char got[8192];
    char pasted[8192];
    CHECK(open_text(&memory, bare, t->to, false, &d) && selected(&d, &target));
    litryn_editor_command c = paste_of(t->text, strlen(t->text), NULL, 0);
    c.formats = t->chosen;
    c.format_count = t->chosen != NULL;
    c.target = target;
    CHECK(run(&d, c, &receipt) && receipt.status == LITRYN_OK &&
          text_of(&d, pasted, sizeof(pasted)));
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

/* Each allocation of a paste with paragraph breaks failing in turn: nothing is written, and nothing
 * is left behind. */
static bool plain_text_fails_whole(void)
{
    static const char text[] = PARAGRAPH "A" PARAGRAPH PARAGRAPH "B\nC" PARAGRAPH;
    test_allocator_state memory = {0};
    opened d;
    litryn_editor_receipt receipt = {0};
    litryn_live_edit_target target;
    char got[8192];
    size_t failed = 0;
    CHECK(open_text(&memory, bare, "\\heading{<<>>One} two", false, &d) && selected(&d, &target));
    litryn_editor_command c = paste_of(text, sizeof(text) - 1, NULL, 0);
    c.formats = &bold;
    c.format_count = 1;
    c.target = target;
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
        CHECK(done || (reached && bytes_are(d.session, d.source) &&
                       litryn_editor_session_state(d.session).revision == c.revision));
    }
    CHECK(failed > 100 && text_of(&d, got, sizeof(got)));
    CHECK(!strcmp(got, "\\blankline\n\n\\heading{A}\n\n\\heading{B\\newline()C}\n\n"
                       "\\heading{One} two"));
    litryn_editor_session_destroy(d.session);
    CHECK(!memory.live_count);
    printf("PASS plain text with paragraph breaks: %zu allocations failing in turn, nothing "
           "written\n",
           failed);
    return true;
}

static bool plain_texts_land(bool show)
{
    bool ok = true;
    for (size_t i = 0; i < COUNT(plain); ++i)
    {
        ok = plain_text_lands(&plain[i], show) && ok;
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
    return plain_text_lands(&pasted, show) && same;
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
    const bool parts[] = {trips_land(show),         hostile_source_is_plain_text(show),
                          bounds_and_replay(),      plain_texts_land(show),
                          plain_text_fails_whole(), copied_texts_land(show)};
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
        puts("copied source: trips, hostile source, bounds and replay passed; plain text, also as "
             "copied, passed");
    }
    return passed ? 0 : 1;
}
