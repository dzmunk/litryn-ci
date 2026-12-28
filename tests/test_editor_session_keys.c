/* The keys at the carets of a text in the editor session (EDITING "From stops to source"). A key
 * held, or pressed before the page has caught up, comes without the range the page steps to its
 * stop, and deletes what the key pressed once does. Letters a face joins to one glyph take each
 * edit as the same letters set apart. */
#include "editor_session_internal.h"
#include "live_session_internal.h"
#include "native_inspection_packet.h"
#include "publication_compile.h"
#include "test_editor_session.h"
#include "test_session_families.h"
#include <ctype.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* What a text of these tests stands in: EB Garamond joins f with i, l and f; tracked text takes no
 * optional ligature. */
static const char declared[] = "\\style(big, font-size: 20pt)\n"
                               "\\document(font-family: \"EB Garamond\")\n"
                               "\\paginate(text){\n";
static const char tracked[] = "\\style(big, font-size: 20pt)\n"
                              "\\document(font-family: \"EB Garamond\", tracking: 0.01em)\n"
                              "\\paginate(text){\n";
static const char right_to_left[] = "\\font(\"Joining\", file: \"fonts/joining.ttf\")\n"
                                    "\\document(font-family: \"Joining\")\n"
                                    "\\paginate(text){\n";
static const char closed[] = "\n}\n";

typedef struct document
{
    test_allocator_state memory;
    litryn_editor_session *session;
    litryn_u64 sequence;
    size_t head; /* The bytes before its text. */
} document;

static bool document_open(document *d, const char *head, const char *text,
                          const litryn_vector *font)
{
    static char source[8192];
    const size_t length = strlen(head) + strlen(text) + strlen(closed);
    CHECK(length < sizeof(source));
    strcpy(source, head);
    strcat(source, text);
    strcat(source, closed);
    *d = (document){.head = strlen(head)};
    litryn_live_policy policy = session_policy();
    policy.document.baseline.code_family = LITRYN_PUBLICATION_CODE_FAMILY;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&d->memory), 5230, &policy,
                                                  source, length, NULL, 0, NULL,
                                                  &d->session) == LITRYN_OK);
    CHECK(!font || litryn_editor_session_library_supply(d->session, "fonts/joining.ttf", font->data,
                                                        font->length) == LITRYN_OK);
    CHECK(ready(d->session));
    return true;
}

static bool document_close(document *d)
{
    litryn_editor_session_destroy(d->session);
    CHECK(!d->memory.live_count && !d->memory.metadata_error);
    return true;
}

static bool execute(document *d, litryn_editor_command c, litryn_editor_receipt *receipt)
{
    c.sequence = ++d->sequence;
    c.revision = litryn_editor_session_state(d->session).revision;
    CHECK(litryn_editor_session_execute(d->session, &c, receipt) == LITRYN_OK);
    return true;
}

/* The history back to the text as it was opened. */
static bool undone(document *d)
{
    litryn_editor_receipt receipt;
    while (litryn_editor_session_history(d->session).cursor)
    {
        CHECK(execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    CHECK(ready(d->session));
    return true;
}

/* The current page's stops, and one of them: false where the page has none of that number. */
static bool stops_of(document *d, const litryn_native_edit **index, litryn_native_edit_view *view)
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(d->session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, view) == LITRYN_OK);
    *index = snap.interaction;
    return true;
}

static bool stop_of(document *d, size_t id, litryn_native_edit_stop *out)
{
    const litryn_native_edit *index;
    litryn_native_edit_view view;
    CHECK(stops_of(d, &index, &view));
    return litryn_native_edit_stop_get(index, view.identity, id, out) == LITRYN_OK;
}

/* One text in two documents, each given the same edit in its own way. */
typedef struct twins
{
    document of[2];
    litryn_live_edit_target at[2]; /* What each has left, once the page is up to date. */
    size_t place;                  /* The edit's, in the text. */
} twins;

static bool twins_open(twins *p, const char *second_head, const char *text)
{
    CHECK(document_open(&p->of[0], declared, text, NULL) &&
          document_open(&p->of[1], second_head, text, NULL));
    return true;
}

static bool twins_close(twins *p)
{
    CHECK(document_close(&p->of[0]) && document_close(&p->of[1]));
    return true;
}

/* A document's text, past its head. */
static const char *text_of(const document *d, size_t *length)
{
    const char *const bytes = (const char *)litryn_editor_session_bytes(d->session, length);
    *length -= d->head;
    return bytes + d->head;
}

static void twins_told(twins *p, const char *what, const char *text)
{
    fprintf(stderr, "%s at %zu of %s\n", what, p->place, text);
    for (size_t i = 0; i < 2; ++i)
    {
        size_t length;
        const char *const bytes = text_of(&p->of[i], &length);
        litryn_native_edit_stop ends[2];
        const bool shown = stop_of(&p->of[i], p->at[i].anchor, &ends[0]) &&
                           stop_of(&p->of[i], p->at[i].focus, &ends[1]);
        fprintf(stderr, "  %s: %.*s\n", i ? "second" : "first", (int)(length - strlen(closed)),
                bytes);
        if (shown)
        {
            fprintf(stderr, "    selected %zu%s to %zu%s\n", ends[0].logical,
                    ends[0].after ? " after" : "", ends[1].logical, ends[1].after ? " after" : "");
        }
    }
}

/* Whether a line wraps right before the stop `at`, of number `id`: where a deletion leaves a caret
 * there it stands at that line's start, else after the letter before it. */
static bool wraps_before(document *d, size_t id, const litryn_native_edit_stop *at)
{
    litryn_native_edit_stop before;
    return !at->after && id && stop_of(d, id - 1, &before) && before.logical == at->logical &&
           before.line != at->line;
}

/* Whether both have the same text and show the same caret or selection, at the same place on the
 * page where they are set alike. */
static bool left_alike(twins *p, bool set_alike)
{
    size_t lengths[2];
    const char *const bytes[2] = {text_of(&p->of[0], &lengths[0]), text_of(&p->of[1], &lengths[1])};
    if (lengths[0] != lengths[1] || memcmp(bytes[0], bytes[1], lengths[0]) != 0)
    {
        return false;
    }
    const bool left = settled_selection(p->of[0].session, &p->at[0]);
    if (settled_selection(p->of[1].session, &p->at[1]) != left)
    {
        return false;
    }
    for (size_t end = 0; left && end < 2; ++end)
    {
        litryn_native_edit_stop a, b;
        const size_t ids[2] = {end ? p->at[0].focus : p->at[0].anchor,
                               end ? p->at[1].focus : p->at[1].anchor};
        CHECK(stop_of(&p->of[0], ids[0], &a) && stop_of(&p->of[1], ids[1], &b));
        const bool wrapped = !set_alike && (wraps_before(&p->of[0], ids[0], &a) ||
                                            wraps_before(&p->of[1], ids[1], &b));
        if (a.logical != b.logical || (a.after != b.after && !wrapped) ||
            (set_alike && (a.page != b.page || a.line != b.line || a.x != b.x)))
        {
            return false;
        }
    }
    return true;
}

/* Backspace, or Delete `after`, at the stop `at`: pressed with the range to the stop beside it, as
 * the page sends it, and held without one, as it sends a key while an answer is out. *sent is
 * false where no stop stands beside it, or where the caret stands in a word. */
static bool key_alike(twins *p, size_t at, bool after, bool *sent)
{
    const litryn_native_edit *index;
    litryn_native_edit_view view;
    litryn_native_edit_hit hit;
    litryn_native_edit_stop stop;
    native_selection place;
    litryn_editor_receipt receipt[2];
    size_t length;
    *sent = false;
    if (!stop_of(&p->of[0], at, &stop))
    {
        return true;
    }
    CHECK(stops_of(&p->of[0], &index, &view) &&
          litryn_native_edit_adjacent(index, view.identity, at, after, &hit) == LITRYN_OK &&
          target_of(p->of[0].session, at, at, &p->at[0]) &&
          target_of(p->of[1].session, at, at, &p->at[1]) &&
          litryn_live_selection_get(p->of[0].session->live, p->at[0], &place) == LITRYN_OK);
    const char *const bytes = text_of(&p->of[0], &length);
    const size_t start = p->place = place.source.start - p->of[0].head;
    if (hit.outcome != LITRYN_NATIVE_EDIT_CARET ||
        (start && start < length && isalnum((unsigned char)bytes[start - 1]) &&
         isalnum((unsigned char)bytes[start])))
    {
        return true;
    }
    *sent = true;
    p->at[0].focus = hit.stop.id;
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(execute(&p->of[i],
                      (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                              .action = after ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                              : LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                              .typing = 5,
                                              .target = p->at[i]},
                      &receipt[i]));
    }
    return receipt[0].status == receipt[1].status &&
           receipt[0].update.committed == receipt[1].update.committed && left_alike(p, true);
}

/* Both keys at every caret of a text but those in a word. */
static bool text_alike(const char *text, size_t *keys)
{
    twins p;
    const litryn_native_edit *index;
    litryn_native_edit_view view;
    CHECK(twins_open(&p, declared, text) && stops_of(&p.of[0], &index, &view));
    const size_t stops = 2 * view.count;
    bool alike = true;
    for (size_t k = 0; k < 2 * stops; ++k)
    {
        bool sent;
        const bool same = key_alike(&p, k / 2, k % 2, &sent);
        if (!same)
        {
            twins_told(&p, k % 2 ? "Delete, pressed and held," : "Backspace, pressed and held,",
                       text);
            CHECK(twins_close(&p) && twins_open(&p, declared, text));
        }
        for (size_t i = 0; same && sent && i < 2; ++i)
        {
            CHECK(undone(&p.of[i]));
        }
        alike = alike && same;
        *keys += sent;
    }
    CHECK(twins_close(&p));
    return alike;
}

/* A text of each kind of thing a key meets, in `count` parts. */
static bool held_keys_alike(size_t part, size_t count)
{
    static const char *const texts[] = {
        "one  two \\strong{three \\emph{four}} five",
        "one\\strong{ two }\\format(big){three }four",
        "\"One\" (two), \\link(\"https://example.org\"){three}: \\{four\\}.",
        "fine office \\strong{ffi} fl",
        "one\\tab() two\\tab()three \\space() four\\space(em)five\\newline six",
        "one\\-two \\--three e\xcc\x81 a^{2} H_{2}O",
        "one\n-- a comment\ntwo\n\nthree\n\n\\blankline\n\nfour",
        "\\heading{one two}\n\nthree\n\n\\quote{four\n\nfive}\n\nsix",
        "\\list{\n  \\item{one}\n  \\item{two \\strong{three}}\n}\n\nfour",
        "\\block(align: center){one\n\ntwo}\n\n\\heading[[three four]]\n\nfive",
        "\\table{\n\\row{one | two \\emph{three}}\n\\row{\\cell{four\n\nfive} | \\cell(rotation: "
        "90deg){six}}\n}\n\nseven",
        "one \\page-number() two \\today three",
        "one\\footnote{two three} four \\footnote{} five",
        "one\\footnote[[ab]] two \\footnote{\\block[[c d]]} three",
        "one \\nosuch(a) two",
        "one \\ellipse(width: 4mm, height: 3mm) two",
        "one two\\ellipse(anchor: free, width: 9mm, height: 6mm) three",
        "\\ellipse(anchor: free, width: 9mm, height: 6mm)\n\none two\n\nthree \\ellipse(anchor: "
        "free, width: 9mm, height: 6mm)",
        "one \\(x + y\\) two\\(z\\)\n\n\\equation{x = y}\n\nthree",
        "one \\verb{a b} two \\verb{c}\n\n\\verbatim{\n  d e\n  f\n}\n\nfour",
    };
    size_t keys = 0;
    size_t failed = 0;
    for (size_t i = part; i < COUNT(texts); i += count)
    {
        failed += !text_alike(texts[i], &keys);
    }
    CHECK(!failed && keys);
    printf("PASS a key held deletes what the key pressed once does: %zu keys\n", keys);
    return true;
}

/* The cells of a cluster cut into its letters, and whether each stop of a document stands beside
 * one of them (`beside`, a byte a stop). */
static bool joined_cells(document *d, unsigned char *beside, size_t stops, size_t *cells)
{
    const litryn_native_edit *index;
    litryn_native_edit_view view;
    CHECK(stops_of(d, &index, &view) && 2 * view.count <= stops);
    memset(beside, 0, stops);
    *cells = 0;
    litryn_native_edit_cell last = {.cluster = SIZE_MAX};
    for (size_t i = 0; i < view.count; ++i)
    {
        litryn_native_edit_cell c;
        CHECK(litryn_native_edit_read_cell(index, i, &c) == LITRYN_OK);
        if (c.cluster != SIZE_MAX && c.cluster == last.cluster && !c.joined_before &&
            !c.joined_after)
        {
            CHECK(c.suppressed || last.suppressed || c.left == last.right);
            ++*cells;
            memset(beside + 2 * i - 2, 1, 4);
        }
        last = c;
    }
    return true;
}

/* A document's page as the browser's inspection module reads it. */
static bool packet_reads(document *d)
{
    const litryn_inspection_limits limits = {200000, 32000000, 1000,  1000000, 1000,
                                             10000,  false,    false, 0};
    const litryn_allocator a = litryn_allocator_system();
    litryn_live_snapshot snap;
    litryn_vector packet = {0};
    litryn_native_inspection *inspection = NULL;
    litryn_native_edit *edit = NULL;
    CHECK(litryn_editor_session_snapshot(d->session, &snap) == LITRYN_OK && snap.interaction);
    CHECK(litryn_vector_init(&packet, a, 1, 1) == LITRYN_OK);
    CHECK(litryn_native_inspection_encode(a, snap.inspection, snap.interaction, 16000000,
                                          &packet) == LITRYN_OK);
    const litryn_result r = litryn_native_inspection_decode(a, packet.data, packet.length, 16000000,
                                                            limits, &inspection, &edit);
    litryn_vector_destroy(&packet);
    litryn_native_edit_destroy(edit);
    litryn_native_inspection_destroy(inspection);
    return r == LITRYN_OK;
}

/* One edit of both documents over [from, to) of their stops. */
static bool edit_alike(twins *p, litryn_editor_command c, size_t from, size_t to)
{
    litryn_editor_receipt receipt[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(target_of(p->of[i].session, from, to, &c.target) &&
              execute(&p->of[i], c, &receipt[i]));
    }
    return receipt[0].status == receipt[1].status &&
           receipt[0].update.committed == receipt[1].update.committed && left_alike(p, false) &&
           packet_reads(&p->of[0]);
}

/* A text whose letters its face joins has the stops of the same letters set apart, and each key,
 * letter typed and mark at them leaves the same: at every stop in or beside a ligature, and over
 * each selection of up to four stops that begins or ends there. */
static bool letters_alike(const char *text, size_t *edits)
{
    static const litryn_editor_command commands[] = {
        {.kind = LITRYN_EDITOR_VISUAL_EDIT,
         .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
         .text = "o",
         .length = 1,
         .typing = 5},
        {.kind = LITRYN_EDITOR_VISUAL_EDIT,
         .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
         .text = "i",
         .length = 1,
         .typing = 5},
        {.kind = LITRYN_EDITOR_VISUAL_EDIT, .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK},
        {.kind = LITRYN_EDITOR_VISUAL_EDIT, .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD},
        {.kind = LITRYN_EDITOR_VISUAL_EDIT, .action = LITRYN_LIVE_EDIT_DELETE_FORWARD},
        {.kind = LITRYN_EDITOR_SET_FORMAT,
         .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG,
         .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON,
         .format_visual = true},
        {.kind = LITRYN_EDITOR_SET_FORMAT,
         .wrapper = LITRYN_AUTHORED_WRAPPER_UNDERLINE,
         .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON,
         .format_visual = true},
    };
    static const char *const names[] = {"\"o\"",  "\"i\"",  "Enter",    "Backspace",
                                        "Delete", "Strong", "Underline"};
    static unsigned char beside[2048];
    twins p;
    const litryn_native_edit *index;
    litryn_native_edit_view view[2];
    size_t joined;
    CHECK(twins_open(&p, tracked, text) && stops_of(&p.of[0], &index, &view[0]) &&
          stops_of(&p.of[1], &index, &view[1]));
    CHECK(joined_cells(&p.of[1], beside, sizeof(beside), &joined) && !joined);
    CHECK(joined_cells(&p.of[0], beside, sizeof(beside), &joined) && packet_reads(&p.of[0]));
    bool alike = joined && view[0].count == view[1].count;
    const size_t stops = 2 * view[0].count;
    if (!alike)
    {
        fprintf(stderr, "%zu letters joined, %zu and %zu cells: %s\n", joined, view[0].count,
                view[1].count, text);
    }
    for (size_t from = 0; alike && from < stops; ++from)
    {
        litryn_native_edit_stop a = {0};
        litryn_native_edit_stop b = {0};
        const bool stands = stop_of(&p.of[0], from, &a);
        alike = stop_of(&p.of[1], from, &b) == stands && a.logical == b.logical;
        for (size_t to = from; alike && stands && beside[from] && to < stops && to < from + 8; ++to)
        {
            litryn_native_edit_stop end;
            if (!stop_of(&p.of[0], to, &end) || (to != from && end.logical == a.logical))
            {
                continue;
            }
            for (size_t k = 0; alike && k < COUNT(commands); ++k)
            {
                litryn_live_edit_target at;
                native_selection place;
                CHECK(target_of(p.of[0].session, from, from, &at) &&
                      litryn_live_selection_get(p.of[0].session->live, at, &place) == LITRYN_OK);
                p.place = place.source.start - p.of[0].head;
                alike = edit_alike(&p, commands[k], from, to);
                if (!alike)
                {
                    twins_told(&p, names[k], text);
                }
                ++*edits;
                CHECK(undone(&p.of[0]) && undone(&p.of[1]));
            }
        }
    }
    CHECK(twins_close(&p));
    return alike;
}

/* A text of each place a ligature stands in, in `count` parts. */
static bool joined_letters_alike(size_t part, size_t count)
{
    static const char *const texts[] = {
        "fine office offl",
        "\\format(kerning: none){of\\-fice f\\-ine}",
        "f\\color(red){i}ne of\\color(red){fi}ce",
        "\\underline{f}ine \\strong{off}ice",
        "\\format(discretionary-ligatures: true){act stone}",
        "e\xcc\x81 fie\xcc\x81 ffi\\color(red){e\xcc\x81}",
        "one\\newline fine\\newline ffi\\newline e\\color(red){\xcc\x81}x",
        "\\heading{fine}\n\n\\list{\\item{office}}\n\n\\quote{fl}",
        "\\table{\\row{fine | \\cell(rotation: 90deg){office}}}",
        "one\\footnote{fine} \\link(\"https://example.org\"){office}",
        "\\-of-fice fi\n\n\\strong{\\-fi}",
        "\\page(p, width: 5in, height: 5in){\\frame(f, x: 0.5in, y: 1in, along: \\path{\\move(x: "
        "0in, y: 1in) \\to(x: 4in, y: 1in, via: (x: 2in, y: 0in))}){fine office}}",
        "\\page(p, width: 5in, height: 5in){\\frame(f, x: 0.5in, y: 1in, width: 0.42in, height: "
        "3in){\\block(kerning: none){difficult\n\none of\\-fice}}}",
    };
    size_t edits = 0;
    size_t failed = 0;
    for (size_t i = part; i < COUNT(texts); i += count)
    {
        failed += !letters_alike(texts[i], &edits);
    }
    CHECK(!failed && edits);
    printf("PASS joined letters are edited as the same letters set apart: %zu edits\n", edits);
    return true;
}

/* A text of `graphemes` from right to left, two of them one glyph, the first of those with a mark:
 * a stop at each one's ends, and a key or a letter there takes or adds one. */
static bool right_to_left_edited(void)
{
    static const char *const graphemes[] = {"\xd8\xb3", "\xd9\x84\xd9\x8e", "\xd8\xa7", "\xd9\x85"};
    static const char *const before[] = {"", "one\\newline "};
    litryn_vector font;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/harfbuzz/test/api/fonts/Estedad-VF.ttf",
                       &font));
    for (size_t line = 0; line < COUNT(before); ++line)
    {
        char text[128];
        strcpy(text, before[line]);
        for (size_t g = 0; g < COUNT(graphemes); ++g)
        {
            strcat(text, graphemes[g]);
        }
        document d;
        unsigned char beside[128];
        size_t joined;
        CHECK(document_open(&d, right_to_left, text, &font) &&
              joined_cells(&d, beside, sizeof(beside), &joined) && joined == 1 && packet_reads(&d));
        /* A character of them is two bytes and one UTF-16 unit. */
        const size_t opening = strlen(before[line]);
        for (size_t g = 0, at = opening; g <= COUNT(graphemes); ++g)
        {
            for (size_t key = 0; key < 3; ++key)
            {
                const litryn_live_edit_action actions[] = {LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                                           LITRYN_LIVE_EDIT_DELETE_BACKWARD,
                                                           LITRYN_LIVE_EDIT_DELETE_FORWARD};
                const size_t taken = key == 1 && g                      ? strlen(graphemes[g - 1])
                                     : key == 2 && g < COUNT(graphemes) ? strlen(graphemes[g])
                                                                        : 0;
                char expected[128];
                const size_t from = key == 1 ? at - taken : at;
                snprintf(expected, sizeof(expected), "%.*s%s%s", (int)from, text,
                         key ? "" : graphemes[0], text + from + taken);
                if (key && !taken)
                {
                    continue;
                }
                litryn_live_edit_target caret;
                litryn_editor_receipt receipt;
                CHECK(byte_stop(d.session, d.head + opening + (at - opening) / 2, &caret));
                CHECK(execute(&d,
                              (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                      .action = actions[key],
                                                      .text = key ? NULL : graphemes[0],
                                                      .length = key ? 0 : strlen(graphemes[0]),
                                                      .target = caret},
                              &receipt) &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
                size_t length;
                const char *const now = text_of(&d, &length);
                const bool right = length == strlen(expected) + strlen(closed) &&
                                   !memcmp(now, expected, strlen(expected));
                if (!right)
                {
                    fprintf(stderr, "key %zu at %zu of %s: %.*s\n", key, at, text, (int)length,
                            now);
                }
                CHECK(right && ready(d.session) && packet_reads(&d) && undone(&d));
            }
            at += g < COUNT(graphemes) ? strlen(graphemes[g]) : 0;
        }
        CHECK(document_close(&d));
    }
    litryn_vector_destroy(&font);
    puts("PASS joined letters from right to left are edited one by one");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(held_keys_alike(0, 2));
    SESSION_CASE(held_keys_alike(1, 2));
    SESSION_CASE(joined_letters_alike(0, 3));
    SESSION_CASE(joined_letters_alike(1, 3));
    SESSION_CASE(joined_letters_alike(2, 3));
    SESSION_CASE(right_to_left_edited());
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
