/* Random edits of random documents, held to what no chosen example shows.
 *
 * Correctness: after each edit, the session's source is the one this test keeps by itself, and its
 * publication is the one a new session composes from those bytes.
 *
 * Cost (--cost): the same edits made in documents that differ only in how much text stands between
 * the edited ends, so that whatever an edit costs more in the longer one is the length's. */
#include "editor_session.h"
#include "native_publication.h"
#include "test.h"
#include "test_live_native.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum
{
    TEXT_CAP = 1 << 22,
    INSERT_CAP = 1 << 15,
    CHANGES = 32,
    HISTORY = 64,
    SIZES = 3
};

/* A document as this test holds it. */
typedef struct text
{
    char *bytes;
    size_t length;
} text;

typedef enum edit_kind
{
    EDIT_LETTER,
    EDIT_WORD,
    EDIT_ERASE,
    EDIT_DELETE,
    EDIT_ENTER,
    EDIT_JOIN,
    EDIT_CUT,
    EDIT_PASTE,
    EDIT_NOTE,
    EDIT_NOTE_DELETE,
    EDIT_STRONG,
    EDIT_HEADING,
    EDIT_LIST,
    EDIT_TABLE,
    EDIT_UNDO,
    EDIT_REDO,
    EDIT_REPLACE,
    EDIT_SETTING,
    EDIT_BROKEN,
    EDIT_KINDS
} edit_kind;

static const char *const kind_names[EDIT_KINDS] = {
    "letter", "word", "erase",       "delete",  "enter",      "join", "cut",
    "paste",  "note", "unnote",      "strong",  "heading",    "list", "table",
    "undo",   "redo", "replace all", "setting", "broken text"};

/* How often each kind is drawn. The kinds after EDIT_REDO reach the whole text, or leave it
 * malformed: a cost run draws none of them. */
static const unsigned kind_weights[EDIT_KINDS] = {20, 6, 8, 5, 12, 8, 3, 4, 5, 3,
                                                  3,  3, 2, 2, 8,  4, 2, 1, 3};

typedef struct change
{
    size_t from, to; /* Bytes of the text before the edit. */
    const char *insert;
    size_t length;
} change;

typedef struct edit
{
    edit_kind kind;
    size_t count;
    change changes[CHANGES];
    char inserted[INSERT_CAP];
} edit;

typedef struct random_state
{
    uint64_t state;
} random_state;

static uint64_t random_next(random_state *r)
{
    uint64_t z = r->state += 0x9e3779b97f4a7c15u;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

static size_t random_below(random_state *r, size_t bound)
{
    return bound ? (size_t)(random_next(r) % bound) : 0;
}

/* Text being written into a buffer of fixed room; what does not fit fails the test. */
typedef struct writer
{
    char *bytes;
    size_t length, room;
} writer;

static void put(writer *w, const char *s)
{
    const size_t n = strlen(s);
    CHECK(n < w->room - w->length);
    memcpy(w->bytes + w->length, s, n + 1);
    w->length += n;
}

static void put_number(writer *w, const char *before, size_t number, const char *after)
{
    char digits[32];
    snprintf(digits, sizeof(digits), "%zu", number);
    put(w, before);
    put(w, digits);
    put(w, after);
}

static const char *const words[] = {"a",
                                    "the",
                                    "of",
                                    "and",
                                    "tide",
                                    "mill",
                                    "water",
                                    "harbour",
                                    "quiet",
                                    "early",
                                    "boats",
                                    "office",
                                    "typesetting",
                                    "paragraph",
                                    "caf\xc3\xa9",
                                    "na\xc3\xafve",
                                    "responsibility",
                                    "\xe2\x80\x93",
                                    "interpretation",
                                    "river",
                                    "stone",
                                    "field",
                                    "light",
                                    "between",
                                    "afternoon",
                                    "fjord",
                                    "waffle"};

static void put_words(writer *w, random_state *r, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        put(w, i ? " " : "");
        put(w, words[random_below(r, sizeof(words) / sizeof(words[0]))]);
    }
}

static void put_note(writer *w, random_state *r)
{
    put(w, "\\footnote{");
    put_words(w, r, 3 + random_below(r, random_below(r, 8) ? 12 : 90));
    put(w, ".}");
}

static void put_list(writer *w, random_state *r)
{
    put(w, random_below(r, 2) ? "\\list(kind: numbered){" : "\\list{");
    for (size_t i = 0, n = 1 + random_below(r, 4); i < n; ++i)
    {
        put(w, "\\item{");
        put_words(w, r, 1 + random_below(r, 25));
        put(w, "}\n");
    }
    put(w, "}");
}

static void put_table(writer *w, random_state *r)
{
    put(w, "\\table{");
    for (size_t i = 0, n = 1 + random_below(r, 8); i < n; ++i)
    {
        put(w, "\\row{");
        put_words(w, r, 1 + random_below(r, 3));
        put(w, " | ");
        put_words(w, r, 1 + random_below(r, 14));
        put(w, "}\n");
    }
    put(w, "}");
}

/* How many of a document's paragraphs have a footnote. */
typedef enum note_use
{
    NOTES_NONE,
    NOTES_SOME,
    NOTES_EVERYWHERE
} note_use;

static void put_paragraph(writer *w, random_state *r, note_use notes)
{
    /* Mostly ordinary paragraphs, some of a few words and a few of several hundred. */
    const size_t shape = random_below(r, 40);
    const size_t count =
        !shape ? 150 + random_below(r, 250) : 1 + random_below(r, shape < 8 ? 12 : 80);
    const size_t half = count / 2;
    put(w, "The ");
    put_words(w, r, half);
    if (notes == NOTES_EVERYWHERE || (notes && !random_below(r, 3)))
    {
        put_note(w, r);
    }
    put(w, " ");
    if (!random_below(r, 8))
    {
        put(w, "\\strong{");
        put_words(w, r, 1 + random_below(r, 5));
        put(w, "} ");
    }
    put_words(w, r, count - half);
    put(w, ".");
}

/* What a document holds besides paragraphs. */
typedef struct document_shape
{
    note_use notes;
    bool structure, contents;
    unsigned columns;
} document_shape;

static void put_block(writer *w, random_state *r, const document_shape *shape)
{
    const size_t at = shape->structure ? random_below(r, 24) : 24;
    if (at < 2)
    {
        put(w, "\\heading(level: 2){");
        put_words(w, r, 2 + random_below(r, 5));
        put(w, "}");
    }
    else if (at == 2)
    {
        put_list(w, r);
    }
    else if (at == 3)
    {
        put_table(w, r);
    }
    else
    {
        put_paragraph(w, r, shape->notes);
    }
    put(w, "\n\n");
}

/* The marks between the edited ends and the text between them. */
static const char front_end[] = "\\heading(level: 2){The middle begins}\n\n";
static const char back_start[] = "\\heading(level: 2){The end begins}\n\n";

/* A document of `front` blocks, `middle` and `back`: the ends are the same whatever `middle` is. */
static text document_make(uint64_t seed, const document_shape *shape, size_t front, size_t middle,
                          size_t back)
{
    static char buffer[TEXT_CAP];
    writer w = {.bytes = buffer, .room = sizeof(buffer)};
    buffer[0] = '\0';
    put(&w, "\\style(basic, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", "
            "align: justify, hyphenate: true)\n\\document(style: basic)\n"
            "\\paginate(text, margin: 0.9in");
    if (shape->columns > 1)
    {
        put_number(&w, ", columns: ", shape->columns, "");
    }
    put(&w, "){\n");
    if (shape->contents)
    {
        put(&w, "\\contents(page-numbers: true)\n\n");
    }
    const size_t counts[3] = {front, middle, back};
    for (uint64_t part = 0; part < 3; ++part)
    {
        random_state r = {seed * 3 + part};
        for (size_t i = 0; i < counts[part]; ++i)
        {
            put_block(&w, &r, shape);
        }
        put(&w, !part ? front_end : part == 1 ? back_start : "The last words.\n}\n");
    }
    text t = {.bytes = malloc(w.length + 1), .length = w.length};
    CHECK(t.bytes);
    memcpy(t.bytes, buffer, w.length + 1);
    return t;
}

static size_t find_from(const text *t, size_t at, size_t end, const char *needle)
{
    const size_t n = strlen(needle);
    for (; at + n <= end; ++at)
    {
        if (!memcmp(t->bytes + at, needle, n))
        {
            return at;
        }
    }
    return SIZE_MAX;
}

static bool lower(char c)
{
    return c >= 'a' && c <= 'z';
}

/* The first space between two words at or after a random place of [from, to). */
static size_t word_space(const text *t, random_state *r, size_t from, size_t to)
{
    for (size_t at = from + 1 + random_below(r, to - from); at + 1 < to; ++at)
    {
        if (t->bytes[at] == ' ' && lower(t->bytes[at - 1]) && lower(t->bytes[at + 1]))
        {
            return at;
        }
    }
    return SIZE_MAX;
}

/* The first paragraph separator at or after a random place of [from, to). */
static size_t separator(const text *t, random_state *r, size_t from, size_t to)
{
    return find_from(t, from + random_below(r, to - from), to, "\n\n");
}

static void one_change(edit *e, size_t from, size_t to)
{
    e->count = 1;
    e->changes[0] =
        (change){.from = from, .to = to, .insert = e->inserted, .length = strlen(e->inserted)};
}

/* A random edit of `kind` within [from, to) of t; false where the text there offers none. */
static bool edit_make(edit *e, edit_kind kind, const text *t, random_state *r, size_t from,
                      size_t to)
{
    e->kind = kind;
    e->count = 0;
    e->inserted[0] = '\0';
    writer w = {.bytes = e->inserted, .room = sizeof(e->inserted)};
    if (kind == EDIT_UNDO || kind == EDIT_REDO)
    {
        return true;
    }
    if (to < from + 8)
    {
        return false;
    }
    if (kind == EDIT_CUT || kind == EDIT_PASTE || kind == EDIT_HEADING || kind == EDIT_LIST ||
        kind == EDIT_TABLE || kind == EDIT_JOIN)
    {
        const size_t at = separator(t, r, from, to);
        if (at == SIZE_MAX)
        {
            return false;
        }
        if (kind == EDIT_JOIN)
        {
            /* Two paragraphs, not a paragraph and a command. */
            if (t->bytes[at - 1] != '.' || at + 2 >= to || t->bytes[at + 2] != 'T')
            {
                return false;
            }
            put(&w, " ");
            one_change(e, at, at + 2);
            return true;
        }
        if (kind == EDIT_CUT)
        {
            size_t end = at;
            for (size_t i = 0, n = 1 + random_below(r, 5); i < n; ++i)
            {
                const size_t next = find_from(t, end + 2, to, "\n\n");
                end = next == SIZE_MAX ? end : next;
            }
            one_change(e, at, end);
            return end > at;
        }
        put(&w, "\n\n");
        if (kind == EDIT_PASTE)
        {
            for (size_t i = 0, n = 1 + random_below(r, 12); i < n; ++i)
            {
                put(&w, i ? "\n\n" : "");
                put_paragraph(&w, r, false);
            }
        }
        else if (kind == EDIT_HEADING)
        {
            put(&w, "\\heading(level: 2){");
            put_words(&w, r, 1 + random_below(r, 5));
            put(&w, "}");
        }
        else if (kind == EDIT_LIST)
        {
            put_list(&w, r);
        }
        else
        {
            put_table(&w, r);
        }
        one_change(e, at, at);
        return true;
    }
    if (kind == EDIT_NOTE_DELETE)
    {
        const size_t at = find_from(t, from + random_below(r, to - from), to, "\\footnote{");
        const size_t end = at == SIZE_MAX ? at : find_from(t, at, to, "}");
        if (end == SIZE_MAX)
        {
            return false;
        }
        one_change(e, at, end + 1);
        return true;
    }
    if (kind == EDIT_SETTING)
    {
        const size_t at = find_from(t, 0, t->length, "font-size: 1");
        if (at == SIZE_MAX)
        {
            return false;
        }
        put(&w, (const char *[]){"0", "1", "2", "3"}[random_below(r, 4)]);
        one_change(e, at + strlen("font-size: 1"), at + strlen("font-size: 1") + 1);
        return true;
    }
    if (kind == EDIT_BROKEN)
    {
        static const char *const pieces[] = {"{",
                                             "}",
                                             "\\",
                                             "|",
                                             "[[",
                                             "]]",
                                             "\\unknown{x}",
                                             "\\(",
                                             ")",
                                             "\n",
                                             "\\footnote{",
                                             "\\strong",
                                             "\xf0\x9f\x9b\xb6" /* No face here has it. */};
        size_t at = from + random_below(r, to - from);
        while (at > from && ((unsigned char)t->bytes[at] & 0xc0u) == 0x80u)
        {
            --at;
        }
        put(&w, pieces[random_below(r, sizeof(pieces) / sizeof(pieces[0]))]);
        one_change(e, at, at);
        return true;
    }
    if (kind == EDIT_REPLACE)
    {
        const char *needle = words[1 + random_below(r, 5)];
        const size_t n = strlen(needle);
        put(&w, words[random_below(r, sizeof(words) / sizeof(words[0]))]);
        for (size_t at = from + 1; e->count < CHANGES && at + n < to; ++at)
        {
            at = find_from(t, at, to, needle);
            if (at == SIZE_MAX || at + n >= to)
            {
                break;
            }
            if (t->bytes[at - 1] == ' ' && t->bytes[at + n] == ' ')
            {
                e->changes[e->count++] =
                    (change){.from = at, .to = at + n, .insert = e->inserted, .length = w.length};
                at += n;
            }
        }
        return e->count != 0;
    }
    const size_t at = word_space(t, r, from, to);
    if (at == SIZE_MAX)
    {
        return false;
    }
    size_t end = at;
    switch (kind)
    {
        case EDIT_LETTER:
            put(&w, (const char *[]){"x", "e", "W", "\xc3\xa9"}[random_below(r, 4)]);
            break;
        case EDIT_WORD:
            put(&w, " ");
            put_words(&w, r, 1 + random_below(r, 4));
            break;
        case EDIT_ENTER:
            put(&w, "\n\nThe");
            break;
        case EDIT_NOTE:
            put_note(&w, r);
            break;
        case EDIT_STRONG:
            put(&w, " \\strong{");
            put_words(&w, r, 1 + random_below(r, 3));
            put(&w, "}");
            break;
        case EDIT_ERASE:
            one_change(e, at - 1, at);
            return true;
        default: /* EDIT_DELETE: up to eight words, all of them ordinary letters. */
            for (size_t i = at + 1, spaces = 0; i < to && spaces < 8; ++i)
            {
                if (t->bytes[i] != ' ' && !lower(t->bytes[i]))
                {
                    break;
                }
                if (t->bytes[i] == ' ')
                {
                    end = i;
                    ++spaces;
                }
            }
            one_change(e, at, end);
            return end > at;
    }
    one_change(e, at, at);
    return true;
}

static text text_copy(const text *t)
{
    text copy = {.bytes = malloc(t->length + 1), .length = t->length};
    CHECK(copy.bytes);
    memcpy(copy.bytes, t->bytes, t->length + 1);
    return copy;
}

static void text_free(text *t)
{
    free(t->bytes);
    *t = (text){0};
}

static text text_edited(const text *t, const edit *e)
{
    size_t length = t->length;
    for (size_t i = 0; i < e->count; ++i)
    {
        length = length - (e->changes[i].to - e->changes[i].from) + e->changes[i].length;
    }
    text out = {.bytes = malloc(length + 1)};
    CHECK(out.bytes);
    size_t at = 0;
    for (size_t i = 0; i <= e->count; ++i)
    {
        const size_t end = i < e->count ? e->changes[i].from : t->length;
        memcpy(out.bytes + out.length, t->bytes + at, end - at);
        out.length += end - at;
        if (i < e->count)
        {
            memcpy(out.bytes + out.length, e->changes[i].insert, e->changes[i].length);
            out.length += e->changes[i].length;
            at = e->changes[i].to;
        }
    }
    out.bytes[out.length] = '\0';
    CHECK(out.length == length);
    return out;
}

/* The session under test with the text it should hold and the texts Undo and Redo go to. */
typedef struct subject
{
    litryn_live_native_policy native;
    litryn_live_policy policy;
    litryn_editor_session *s;
    litryn_live_report report;
    litryn_u64 sequence;
    text now;
    text undo[HISTORY], redo[HISTORY];
    size_t undos, redos;
} subject;

/* The pages the editor would have in view: two at the edited end, or every page. */
static void view_set(subject *t, bool view, bool at_end)
{
    t->native.exact_set = view;
    t->native.exact_from = 0;
    t->native.exact_pages = view ? 2 : 0;
    litryn_live_snapshot snap;
    litryn_native_edit_view edits;
    if (view && at_end && litryn_editor_session_snapshot(t->s, &snap) == LITRYN_OK &&
        snap.interaction && litryn_native_edit_get(snap.interaction, &edits) == LITRYN_OK &&
        edits.pages > 2)
    {
        t->native.exact_from = edits.pages - 2;
        t->native.exact_pages = edits.pages;
    }
}

static void subject_open(subject *t, const text *source, bool verify)
{
    *t = (subject){.native = session_native, .now = text_copy(source)};
    t->native.reuse_plans = t->native.update_sections = true;
    t->native.queries_elsewhere = t->native.glyph_runs = true;
    t->native.publication_reuse =
        verify ? LITRYN_PUBLICATION_REUSE_VERIFY : LITRYN_PUBLICATION_REUSE_ON;
    t->native.retention_allocator = test_allocator_filled(false);
    t->policy = session_policy();
    t->policy.native = &t->native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_filled(false), 8, &t->policy,
                                                  source->bytes, source->length, NULL, 0, NULL,
                                                  &t->s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK);
}

static void texts_free(text *texts, size_t *count)
{
    while (*count)
    {
        text_free(&texts[--*count]);
    }
}

static void subject_close(subject *t)
{
    litryn_editor_session_destroy(t->s);
    texts_free(t->undo, &t->undos);
    texts_free(t->redo, &t->redos);
    text_free(&t->now);
}

static void text_push(text *texts, size_t *count, text t)
{
    if (*count == HISTORY)
    {
        text_free(&texts[0]);
        memmove(texts, texts + 1, (HISTORY - 1) * sizeof(*texts));
        --*count;
    }
    texts[(*count)++] = t;
}

/* The UTF-16 units of the text before byte `at`, counted on from an earlier place. */
static size_t units_to(const text *t, size_t *byte, size_t *units, size_t at)
{
    for (; *byte < at; ++*byte)
    {
        const unsigned char b = (unsigned char)t->bytes[*byte];
        *units += (b & 0xc0u) == 0x80u ? 0 : b >= 0xf0u ? 2 : 1;
    }
    return *units;
}

/* The command and its publication: what a key costs, in a function of its own for a profiler to
 * count (callgrind --toggle-collect=measured_edit --dump-after=measured_edit). */
__attribute__((noinline)) static litryn_result measured_edit(litryn_editor_session *s,
                                                             const litryn_editor_command *command,
                                                             litryn_editor_receipt *receipt,
                                                             litryn_live_report *report)
{
    const litryn_result r = litryn_editor_session_execute(s, command, receipt);
    return r == LITRYN_OK && receipt->status == LITRYN_OK ? litryn_editor_session_prepare(s, report)
                                                          : r;
}

static double now_ms(void)
{
    struct timespec t;
    CHECK(timespec_get(&t, TIME_UTC));
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* One edit made and published. False with a reason where the session does not take it as this
 * test's own text does. */
static bool subject_edit(subject *t, const edit *e, double *ms, const char **why)
{
    litryn_editor_source_change changes[CHANGES];
    litryn_editor_command command = {.sequence = ++t->sequence,
                                     .revision = litryn_editor_session_state(t->s).revision,
                                     .kind = e->kind == EDIT_UNDO   ? LITRYN_EDITOR_UNDO
                                             : e->kind == EDIT_REDO ? LITRYN_EDITOR_REDO
                                                                    : LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = changes,
                                     .count = e->count};
    text next;
    if (e->kind == EDIT_UNDO || e->kind == EDIT_REDO)
    {
        const bool undo = e->kind == EDIT_UNDO;
        text *from = undo ? t->undo : t->redo;
        size_t *count = undo ? &t->undos : &t->redos;
        CHECK(*count);
        next = from[--*count];
        text_push(undo ? t->redo : t->undo, undo ? &t->redos : &t->undos, t->now);
        command.changes = NULL;
    }
    else
    {
        size_t byte = 0, units = 0;
        for (size_t i = 0; i < e->count; ++i)
        {
            const change *c = &e->changes[i];
            changes[i].from = units_to(&t->now, &byte, &units, c->from);
            changes[i].to = units_to(&t->now, &byte, &units, c->to);
            changes[i].text = c->insert;
            changes[i].length = c->length;
        }
        next = text_edited(&t->now, e);
        text_push(t->undo, &t->undos, t->now);
        texts_free(t->redo, &t->redos);
    }
    t->now = next;
    litryn_editor_receipt receipt = {0};
    const double before = now_ms();
    const litryn_result r = measured_edit(t->s, &command, &receipt, &t->report);
    *ms = now_ms() - before;
    if (r != LITRYN_OK || receipt.status != LITRYN_OK)
    {
        *why = "the session refused the edit";
        return false;
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->s, &length);
    if (length != t->now.length || memcmp(bytes, t->now.bytes, length))
    {
        *why = "the source is not the edited text";
        return false;
    }
    return true;
}

static bool same_bytes(litryn_vector *a, litryn_vector *b)
{
    const bool same =
        a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length));
    litryn_vector_destroy(a);
    litryn_vector_destroy(b);
    return same;
}

static bool same_cells(const litryn_native_edit *warm, const litryn_native_edit *cold)
{
    litryn_native_edit_view w, c;
    if (!warm || !cold)
    {
        return !warm == !cold;
    }
    CHECK(litryn_native_edit_get(warm, &w) == LITRYN_OK &&
          litryn_native_edit_get(cold, &c) == LITRYN_OK);
    if (w.count != c.count || w.targets != c.targets || w.lines != c.lines || w.pages != c.pages)
    {
        return false;
    }
    for (size_t i = 0; i < w.count; ++i)
    {
        litryn_native_edit_cell a, b;
        CHECK(litryn_native_edit_read_cell(warm, i, &a) == LITRYN_OK &&
              litryn_native_edit_read_cell(cold, i, &b) == LITRYN_OK);
        if (a.target != b.target || a.cluster != b.cluster || a.start != b.start ||
            a.navigation_group != b.navigation_group || a.left != b.left || a.top != b.top ||
            a.right != b.right || a.bottom != b.bottom || a.page != b.page || a.line != b.line ||
            a.length != b.length || a.kind != b.kind ||
            a.logical_before_word != b.logical_before_word ||
            a.logical_after_word != b.logical_after_word || a.rtl != b.rtl ||
            a.suppressed != b.suppressed || a.singleton_right != b.singleton_right)
        {
            const litryn_native_edit_cell *const both[2] = {&a, &b};
            for (size_t k = 0; k < 2; ++k)
            {
                const litryn_native_edit_cell *x = both[k];
                fprintf(stderr,
                        "%s cell %zu: page %zu line %zu start %zu length %zu kind %d left %lld "
                        "right %lld word %zu to %zu\n",
                        k ? "new session's" : "session's", i, (size_t)x->page, (size_t)x->line,
                        (size_t)x->start, (size_t)x->length, (int)x->kind, (long long)x->left,
                        (long long)x->right, (size_t)x->logical_before_word,
                        (size_t)x->logical_after_word);
            }
            return false;
        }
    }
    return true;
}

/* The publication is the one a new session composes from the same bytes: the facts, every
 * editing cell and the PDF, or the same refusal. Says what differs. */
static bool equals_cold(litryn_editor_session *s, const litryn_live_report *warm, const text *t,
                        size_t *compared, const char **why)
{
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    litryn_live_report report;
    CHECK(litryn_editor_session_create_with_files(test_allocator_filled(true), 7, &policy, t->bytes,
                                                  t->length, NULL, 0, NULL, &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK);
    *why = NULL;
    if (warm->phase != report.phase || warm->status != report.status)
    {
        fprintf(stderr, "phase %d status %d, new session: phase %d status %d\n", (int)warm->phase,
                (int)warm->status, (int)report.phase, (int)report.status);
        *why = "the outcome is not a new session's";
    }
    else if (report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK)
    {
        ++*compared;
        const size_t cap = (size_t)1 << 30;
        litryn_vector a = {0}, b = {0};
        const litryn_result ra =
            litryn_editor_session_facts(s, warm->revision, warm->publication, cap, &a);
        const litryn_result rb =
            litryn_editor_session_facts(cold, report.revision, report.publication, cap, &b);
        *why = ra != rb || !same_bytes(&a, &b) ? "the facts differ" : NULL;
        litryn_live_snapshot ws, cs;
        CHECK(litryn_editor_session_snapshot(s, &ws) == LITRYN_OK &&
              litryn_editor_session_snapshot(cold, &cs) == LITRYN_OK);
        *why = !*why && !same_cells(ws.interaction, cs.interaction) ? "the editing cells differ"
                                                                    : *why;
        litryn_vector pa = {0}, pb = {0};
        const litryn_result pra = litryn_editor_session_proof(s, warm->revision, warm->publication,
                                                              true, 0, cap, false, &pa);
        const litryn_result prb = litryn_editor_session_proof(
            cold, report.revision, report.publication, true, 0, cap, false, &pb);
        const bool painted = pra == prb && same_bytes(&pa, &pb);
        *why = !*why && !painted ? "the PDF differs" : *why;
    }
    litryn_editor_session_destroy(cold);
    return !*why;
}

/* Every page of the current text exact, as the editor completes a publication made for a view. */
static void subject_complete(subject *t)
{
    view_set(t, false, false);
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK);
}

static bool subject_ready(const subject *t)
{
    return t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK;
}

static edit_kind kind_draw(random_state *r, const subject *t, bool local)
{
    /* A text that is refused compares little: it is mostly undone at once. */
    if (t->undos && !subject_ready(t) && random_below(r, 4))
    {
        return EDIT_UNDO;
    }
    for (;;)
    {
        size_t total = 0;
        for (size_t k = 0; k < EDIT_KINDS; ++k)
        {
            total += local && k > EDIT_REDO ? 0 : kind_weights[k];
        }
        size_t at = random_below(r, total);
        size_t k = 0;
        for (; at >= kind_weights[k]; ++k)
        {
            at -= kind_weights[k];
        }
        if ((k != EDIT_UNDO || t->undos) && (k != EDIT_REDO || t->redos))
        {
            return (edit_kind)k;
        }
    }
}

/* A change to the bytes already there makes no step Undo could take back. */
static bool edit_is_nothing(const text *t, const edit *e)
{
    bool nothing = e->count != 0;
    for (size_t i = 0; i < e->count; ++i)
    {
        const change *c = &e->changes[i];
        nothing = nothing && c->to - c->from == c->length &&
                  !memcmp(t->bytes + c->from, c->insert, c->length);
    }
    return nothing;
}

/* The next edit of t within the text's start or its end. */
static void edit_draw(edit *e, random_state *r, const subject *t, bool local, bool *at_end)
{
    for (;;)
    {
        *at_end = random_below(r, 2) != 0;
        const text *now = &t->now;
        const size_t body = find_from(now, 0, now->length, "){\n");
        const size_t middle = find_from(now, 0, now->length, front_end);
        const size_t end = find_from(now, 0, now->length, back_start);
        /* A text whose marks an edit broke is edited anywhere. */
        size_t from = body == SIZE_MAX ? 0 : body + 3, to = now->length;
        if (middle != SIZE_MAX && end != SIZE_MAX && middle < end && from < middle)
        {
            to = *at_end ? to : middle;
            from = *at_end ? end + strlen(back_start) : from;
        }
        if (edit_make(e, kind_draw(r, t, local), now, r, from, to) && !edit_is_nothing(now, e))
        {
            return;
        }
    }
}

static void keep_text(const char *directory, uint64_t seed, size_t number, const char *name,
                      const text *t)
{
    char path[1024];
    const int n = snprintf(path, sizeof(path), "%s/random-%llu-%zu-%s.litryn", directory,
                           (unsigned long long)seed, number, name);
    CHECK(n > 0 && (size_t)n < sizeof(path));
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(t->bytes, 1, t->length, f) == t->length && !fclose(f));
    fprintf(stderr, "  %s\n", path);
}

/* Whether the last build went on from the one before, failed, and was composed whole instead: its
 * publication is right and shows nothing of the fault. */
static bool subject_fell_back(const subject *t)
{
    if (!subject_ready(t) || t->report.flow_speculation_failure == LITRYN_OK)
    {
        return false;
    }
    fprintf(stderr, "a build's own attempt failed with status %d\n",
            (int)t->report.flow_speculation_failure);
    return true;
}

/* The publication after an edit, all its pages composed, compared with a new session's. What a
 * build that goes on from the last one refuses, as a verified one does what it finds wrong, a
 * later build composes whole and takes: the edit's own must have been taken too. */
static void edit_compared(subject *t, size_t *compared, const char **why)
{
    const bool edited = subject_ready(t);
    bool whole = subject_fell_back(t);
    subject_complete(t);
    whole = whole || subject_fell_back(t);
    if (whole)
    {
        *why = "a build going on from the last one failed and was composed whole";
        return;
    }
    if (!edited && subject_ready(t))
    {
        *why = "only a build after the edit's own takes it";
        return;
    }
    equals_cold(t->s, &t->report, &t->now, compared, why);
}

/* `edits` random edits of the document `seed` makes, each compared with a new session. With
 * `noted` every paragraph has a footnote and nothing but paragraphs stands about them, the edits
 * are to their words, and each build is verified: nearly every one goes on from the last. */
static bool check_seed(uint64_t seed, size_t edits, bool noted)
{
    random_state r = {seed ^ 0x5bd1e995u};
    /* One draw to a statement: within one, each compiler orders them its own way and would make
     * another document of the seed. */
    document_shape shape = {0};
    shape.notes = random_below(&r, 2) ? NOTES_SOME : NOTES_NONE;
    shape.structure = random_below(&r, 3) != 0;
    shape.contents = !random_below(&r, 4);
    shape.columns = 1 + (unsigned)random_below(&r, 3) / 2;
    if (noted)
    {
        shape = (document_shape){.notes = NOTES_EVERYWHERE, .columns = shape.columns};
    }
    const size_t middle = random_below(&r, 60);
    const size_t before_it = 4 + random_below(&r, 30);
    const size_t after_it = 2 + random_below(&r, 20);
    text source = document_make(seed, &shape, before_it, middle, after_it);
    static subject t;
    const bool verified = noted || seed % 4 == 3;
    subject_open(&t, &source, verified);
    text_free(&source);
    /* A document neither session sets would agree with anything. */
    if (!subject_ready(&t))
    {
        fprintf(stderr, "FAIL seed %llu: the document does not open: phase %d status %d\n",
                (unsigned long long)seed, (int)t.report.phase, (int)t.report.status);
        const char *directory = getenv("LITRYN_RANDOM_KEEP");
        if (directory)
        {
            keep_text(directory, seed, 0, "opened", &t.now);
        }
        subject_close(&t);
        return false;
    }
    size_t compared = 0, refused = 0;
    static edit e;
    const char *why = NULL;
    size_t k = 0;
    for (; k < edits && !why; ++k)
    {
        bool at_end = false;
        edit_draw(&e, &r, &t, noted, &at_end);
        /* Mostly as the editor publishes, two pages exact and then the rest; some edits leave the
         * rest to a later one, as keys typed faster than the pages are completed do. */
        view_set(&t, random_below(&r, 4) != 0, at_end);
        text before = text_copy(&t.now);
        double ms;
        if (subject_edit(&t, &e, &ms, &why) && (k + 1 == edits || random_below(&r, 3)))
        {
            edit_compared(&t, &compared, &why);
            refused += !subject_ready(&t);
        }
        if (why)
        {
            /* Whether the last edit alone shows it, on a session opened at the text before it. */
            const char *alone = NULL;
            static subject again;
            subject_open(&again, &before, verified);
            if (e.count && subject_edit(&again, &e, &ms, &alone))
            {
                edit_compared(&again, &compared, &alone);
            }
            subject_close(&again);
            fprintf(stderr, "FAIL seed %llu edit %zu (%s): %s; %s\n", (unsigned long long)seed, k,
                    kind_names[e.kind], why,
                    alone ? "this edit alone shows it" : "only after the edits before it");
            for (size_t i = 0; i < e.count && i < 3; ++i)
            {
                fprintf(stderr, "  bytes %zu to %zu become \"%.*s\"\n", e.changes[i].from,
                        e.changes[i].to, (int)e.changes[i].length, e.changes[i].insert);
            }
            const char *directory = getenv("LITRYN_RANDOM_KEEP");
            if (directory)
            {
                keep_text(directory, seed, k, "before", &before);
                keep_text(directory, seed, k, "after", &t.now);
            }
        }
        text_free(&before);
    }
    subject_close(&t);
    if (!why)
    {
        printf("PASS seed %llu%s: %zu edits, %zu publications a new session's, %zu refused as its "
               "are\n",
               (unsigned long long)seed, noted ? " noted" : "", k, compared, refused);
    }
    return !why;
}

/* The same `edits` local edits in documents whose middles hold 0 blocks, `middle` and three times
 * that: a line for each, the milliseconds and the capacity passes at each length.
 * An edit is made in the shortest text and carried to the others by its distance from the nearer
 * end, where all three are the same. */
static bool cost_seed(uint64_t seed, size_t edits, size_t middle, const document_shape *shape)
{
    static subject t[SIZES];
    random_state r = {seed ^ 0x5bd1e995u};
    for (size_t i = 0; i < SIZES; ++i)
    {
        text source = document_make(seed, shape, 90, (size_t[]){150, middle, middle * 3}[i], 60);
        subject_open(&t[i], &source, false);
        text_free(&source);
        CHECK(t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK && snap.interaction &&
              litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
        printf("%s%zu", i ? " " : "pages ", view.pages);
    }
    printf("\n");
    static edit e;
    static edit carried;
    for (size_t k = 0; k < edits; ++k)
    {
        bool at_end = false;
        edit_draw(&e, &r, &t[0], true, &at_end);
        const size_t shortest = t[0].now.length;
        printf("edit %zu %s %s", k, kind_names[e.kind], at_end ? "end" : "start");
        for (size_t i = 0; i < SIZES; ++i)
        {
            carried = e;
            for (size_t c = 0; c < e.count; ++c)
            {
                const size_t moved =
                    at_end ? t[i].now.length - (i ? shortest : t[i].now.length) : 0;
                carried.changes[c].from += moved;
                carried.changes[c].to += moved;
                carried.changes[c].insert = e.inserted;
            }
            view_set(&t[i], true, at_end);
            double ms;
            const char *why = NULL;
            const bool made = subject_edit(&t[i], &carried, &ms, &why);
            if (!made)
            {
                fprintf(stderr, "\nseed %llu edit %zu: %s\n", (unsigned long long)seed, k, why);
            }
            CHECK(made && t[i].report.phase == LITRYN_LIVE_READY);
            printf(" | %.2f %zu", ms, t[i].report.flow_passes);
        }
        printf("\n");
        fflush(stdout);
    }
    for (size_t i = 0; i < SIZES; ++i)
    {
        subject_close(&t[i]);
    }
    return true;
}

/* A publication compared with a new session's of a text one letter apart: must be found to differ.
 */
static bool difference_found(void)
{
    const document_shape shape = {.notes = true, .columns = 1};
    text source = document_make(1, &shape, 12, 0, 4);
    static subject t;
    subject_open(&t, &source, false);
    size_t compared = 0;
    const char *why = NULL;
    CHECK(equals_cold(t.s, &t.report, &source, &compared, &why) && compared == 1);
    const size_t at = find_from(&source, 0, source.length, "The last words.");
    CHECK(at != SIZE_MAX);
    source.bytes[at + 4] = 'm';
    CHECK(!equals_cold(t.s, &t.report, &source, &compared, &why) && compared == 2);
    text_free(&source);
    subject_close(&t);
    printf("PASS a difference of one letter is found: %s\n", why);
    return true;
}

/* One edit of the text in the file at `path`: bytes [from, to) become `insert`. A failure the
 * random edits found, made small enough to read. */
static bool replay(const char *path, size_t from, size_t to, const char *insert)
{
    static char buffer[TEXT_CAP];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    text source = {.bytes = buffer, .length = fread(buffer, 1, sizeof(buffer) - 1, f)};
    CHECK(!fclose(f) && from <= to && to <= source.length && strlen(insert) < INSERT_CAP);
    buffer[source.length] = '\0';
    static subject t;
    static edit e;
    subject_open(&t, &source, false);
    if (!subject_ready(&t))
    {
        printf("the document does not open: phase %d status %d, layout phase %zu, flow outcome %u, "
               "story %zu\n",
               (int)t.report.phase, (int)t.report.status, t.report.layout_phase,
               t.report.flow_outcome, t.report.flow_failed);
        subject_close(&t);
        return false;
    }
    strcpy(e.inserted, insert);
    one_change(&e, from, to);
    double ms;
    size_t compared = 0;
    const char *why = NULL;
    const bool same =
        subject_edit(&t, &e, &ms, &why) && equals_cold(t.s, &t.report, &t.now, &compared, &why);
    printf("%s\n", same ? "a new session's" : why);
    subject_close(&t);
    return same;
}

/* No arguments: the fixed seeds. LITRYN_FUZZ_ROUNDS=N makes them N times as many.
 * --seeds FROM COUNT EDITS: those seeds, going on past a failure.
 * --replay FILE FROM TO TEXT: one edit of a file, compared with a new session.
 * --cost SEED EDITS MIDDLE plain|notes|structure: what the same edits cost at three lengths. */
int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    size_t failed = 0;
    if (argc == 6 && !strcmp(argv[1], "--cost"))
    {
        const document_shape shape = {.notes = strcmp(argv[5], "notes") ? NOTES_NONE : NOTES_SOME,
                                      .structure = !strcmp(argv[5], "structure"),
                                      .columns = 1};
        failed = !cost_seed(strtoull(argv[2], NULL, 10), (size_t)strtoull(argv[3], NULL, 10),
                            (size_t)strtoull(argv[4], NULL, 10), &shape);
    }
    else if (argc == 6 && !strcmp(argv[1], "--replay"))
    {
        failed = !replay(argv[2], (size_t)strtoull(argv[3], NULL, 10),
                         (size_t)strtoull(argv[4], NULL, 10), argv[5]);
    }
    else
    {
        const bool noted = argc == 5 && !strcmp(argv[1], "--noted");
        const bool given = noted || (argc == 5 && !strcmp(argv[1], "--seeds"));
        const char *rounds = getenv("LITRYN_FUZZ_ROUNDS");
        const uint64_t from = given ? strtoull(argv[2], NULL, 10) : 1;
        const uint64_t count =
            given ? strtoull(argv[3], NULL, 10)
                  : (test_size_reduced() ? 2u : 12u) * (rounds ? strtoull(rounds, NULL, 10) : 1u);
        const size_t edits = given ? (size_t)strtoull(argv[4], NULL, 10) : 25;
        CHECK(argc == 1 || given);
        CHECK(difference_found());
        for (uint64_t seed = from; seed < from + count; ++seed)
        {
            failed += !check_seed(seed, edits, noted);
            if (!given)
            {
                failed += !check_seed(seed, edits, true);
            }
            fflush(stdout);
        }
        printf("%zu of %llu documents failed\n", failed,
               (unsigned long long)(given ? count : 2 * count));
    }
    litryn_font_opentype_destroy(session_native.fonts);
    return failed ? 1 : 0;
}
