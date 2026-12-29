/* Every ordinary command over every ordinary selection (EDITING "Ranges across targets"): each
 * construct a paragraph can hold, selected inside, whole, from inside it, to inside it, across it,
 * across paragraphs and from or to a blank line and an empty line inside a paragraph, given each
 * format on and off, a font, size, colour, style, alignment and paragraph kind, copied, cut,
 * deleted, typed over, pasted over and split by Enter; and each Shift key from each place a caret
 * stands, and a press with Shift in each line from each such place. An applied command keeps what
 * it must: a format changes no shown character, then reads as set and keeps the selection, an edit
 * at a caret shows what was typed and nothing else new, a deleted selection leaves the text beside
 * it with one space less where that parts nothing, and Undo gives the bytes back exactly. A refusal
 * is counted by the reason a writer is given.
 * --ligatures sets the same in EB Garamond with words whose letters it joins (joined_words), the
 * selections ending inside these glyphs. --table prints every outcome that is not applied, one a
 * line. */
#include "editor_session_internal.h"
#include "live_session_internal.h"
#include "native_pointer.h"
#include "test_editor_session.h"
#include "test_session_families.h"

#include <ctype.h>

/* What a selection's places are in a construct's source: its words are `kone ktwo kthree`, with
 * `beta` before it and `gamma` after it. */
typedef struct construct
{
    const char *name;
    const char *text; /* The construct as written. */
    bool block;       /* It stands between paragraphs. */
    bool words;       /* It holds the three words, else it is one thing. */
    const char *head; /* Declarations it needs, or NULL. */
} construct;

static const construct constructs[] = {
    {"plain", "kone ktwo kthree", false, true, NULL},
    {"strong", "\\strong{kone ktwo kthree}", false, true, NULL},
    {"emph", "\\emph{kone ktwo kthree}", false, true, NULL},
    {"underline", "\\underline{kone ktwo kthree}", false, true, NULL},
    {"color", "\\color(accent){kone ktwo kthree}", false, true, NULL},
    {"format", "\\format(font-size: 14pt){kone ktwo kthree}", false, true, NULL},
    {"named-format", "\\format(heavy){kone ktwo kthree}", false, true, NULL},
    {"nested", "\\strong{kone \\emph{ktwo} kthree}", false, true, NULL},
    {"script", "x^{kone ktwo kthree}", false, true, NULL},
    {"subscript", "x_{kone ktwo kthree}", false, true, NULL},
    {"link", "\\link(\"https://example.org\"){kone ktwo kthree}", false, true, NULL},
    {"verb", "\\verb{kone ktwo kthree}", false, true, NULL},
    {"verb-literal", "\\verb[[kone ktwo kthree]]", false, true, NULL},
    {"verb-braces", "\\verb{kone {ktwo} kthree}", false, true, NULL},
    {"verb-bracket", "\\verb[[kone ]ktwo kthree]]", false, true, NULL},
    {"verb-literal-dot", "\\verb[=[kone ktwo kthree]=].", false, true, NULL},
    {"verbatim", "\\verbatim{\nkone ktwo kthree\nkfour\n}", true, true, NULL},
    {"verbatim-line", "\\verbatim{\nkone ktwo kthree\n}", true, true, NULL},
    {"ref", "\\ref(place, show: title)", false, false, NULL},
    {"maths", "\\(a + b\\)", false, false, NULL},
    {"footnote", "\\footnote{A note.}", false, false, NULL},
    {"newline", "\\newline ", false, false, NULL},
    {"line-breaks", "kone\\newline()ktwo\\newline()\\newline()kthree", false, true, NULL},
    {"line-breaks-formats",
     "\\strong{kone}\\newline()\\newline()\\emph{ktwo}\\newline()\\newline()kthree", false, true,
     NULL},
    {"line-break-last", "kone ktwo\\newline()\n\nkthree", true, true, NULL},
    {"line-break-first", "\\newline()kone ktwo kthree", true, true, NULL},
    {"line-separators", "kone\u2028ktwo\u2028\u2028kthree", false, true, NULL},
    {"tab", "\\tab ", false, false, NULL},
    {"space", "\\space ", false, false, NULL},
    {"nobreak", "\\nobreak{kone ktwo kthree}", false, true, NULL},
    {"page-number", "\\page-number ", false, false, NULL},
    {"object", "\\rectangle(width: 0.3in, height: 0.1in, fill: accent)", false, false, NULL},
    {"figure",
     "\\figure(f){\\group(width: 1in, height: 0.3in){\\rectangle(width: 1in, "
     "height: 0.3in, fill: accent)}\n\\caption{kone ktwo kthree}}",
     true, true, NULL},
    {"comment-line", "\n-- A remark.\n", false, false, NULL},
    {"comment-line-emph", "\n-- A remark.\n\\emph{kone ktwo kthree}", false, true, NULL},
    {"comment-line-between", "-- A remark.", true, false, NULL},
    {"blank-line", "\\blankline", true, false, NULL},
    {"blank-lines", "\\blankline\n\n\\blankline", true, false, NULL},
    {"heading", "\\heading{kone ktwo kthree}", true, true, NULL},
    {"list-item", "\\list{\n\\item{kone ktwo kthree}\n\\item{Another item}\n}", true, true, NULL},
    {"table-cell", "\\table{\\row{kone ktwo kthree | Beside}\n\\row{Under | Last}}", true, true,
     NULL},
    {"list-items", "\\list{\n\\item{kone}\n\\item{ktwo}\n\\item{kthree}\n}", true, true, NULL},
    {"item-paragraphs", "\\list{\n\\item{\nkone\n\nktwo\n\n\\list{\n\\item{kthree}\n}\n}\n}", true,
     true, NULL},
    {"quote-paragraphs", "\\quote{\nkone\n\nktwo\n\nkthree\n}", true, true, NULL},
    {"table-cells", "\\table{\\row{kone | ktwo}\n\\row{kthree | Last}}", true, true, NULL},
    {"quote", "\\quote{kone ktwo kthree}", true, true, NULL},
    {"block", "\\block(space-after: 6pt){kone ktwo kthree}", true, true, NULL},
    {"block-shared", "\\block(space-after: 6pt){kone ktwo kthree\n\nkfour}", true, true, NULL},
    {"equation", "\\equation{a + b}", true, false, NULL},
    {"command", "\\saying ", false, false, "\\command(saying){ return \"Many words said\" }\n"},
    {"command-body", "\\marking{kone ktwo kthree}", false, true,
     "\\command(marking, takes: inline){ return doc.forward(body) }\n"},
    {"command-alone", "\\marking{kone ktwo kthree}", true, true,
     "\\command(marking, takes: inline){ return doc.forward(body) }\n"},
    {"command-in-block", "\\block(space-after: 6pt){\\marking{kone ktwo kthree}}", true, true,
     "\\command(marking, takes: inline){ return doc.forward(body) }\n"},
    {"command-blocks", "\\boxed{kone ktwo kthree}", true, true,
     "\\command(boxed, takes: blocks, returns: blocks){ return doc.forward(body) }\n"},
    {"artwork-use", "\\stamp ", false, false,
     "\\artwork(stamp){\\rectangle(width: 0.3in, height: 0.1in, fill: accent)}\n"},
    {"problem-word", "\\unknown ", false, false, NULL},
    {"problem-name", "\\unknown{kone ktwo kthree}", false, false, NULL},
    {"escape", "kone \\{ktwo\\} kthree", false, true, NULL},
    {"literal-group", "[[kone ktwo kthree]]", false, true, NULL},
    {"strong-literal", "\\strong[[kone ktwo kthree]]", false, true, NULL},
    {"format-literal", "\\format(font-size: 14pt)[=[kone {ktwo} kthree]=]", false, true, NULL},
    {"heading-literal", "\\heading[[kone ktwo kthree]]", true, true, NULL},
    {"item-literal", "\\list{\n\\item[[kone ktwo kthree]]\n\\item{Another item}\n}", true, true,
     NULL},
    {"strong-maths", "\\strong{kone ktwo kthree} \\(a + b\\) here", true, true, NULL},
};

/* The constructs whose body is a literal group, as each is written once its text is changed. */
static const struct
{
    const char *name, *text;
} braced[] = {
    {"strong-literal", "\\strong{kone ktwo kthree}"},
    {"format-literal", "\\format(font-size: 14pt){kone \\{ktwo\\} kthree}"},
    {"heading-literal", "\\heading{kone ktwo kthree}"},
    {"item-literal", "\\list{\n\\item{kone ktwo kthree}\n\\item{Another item}\n}"},
};

enum
{
    CONSTRUCTS = sizeof(constructs) / sizeof(*constructs)
};

/* The words, and as --ligatures writes them: the glyph of fi, fl, ff or ffi at each end. */
static const char *const joined_words[][2] = {{"kone", "fine"},     {"ktwo", "fiff"},
                                              {"kthree", "flaffi"}, {"kfour", "fifth"},
                                              {"beta", "fita"},     {"gamma", "gaffi"}};
static bool ligatures;

typedef enum place
{
    INSIDE,
    WHOLE,
    STARTS_IN,
    ENDS_IN,
    SPANS,
    FROM_ABOVE,
    TO_BELOW,
    FROM_IT, /* From the start of a construct that is one thing. */
    TO_IT,
    FROM_LINE, /* From an empty line inside a paragraph (empty_line). */
    TO_LINE,
    PLACES
} place;

static const char *const place_names[PLACES] = {"inside", "whole",      "starts-in", "ends-in",
                                                "spans",  "from-above", "to-below",  "from-it",
                                                "to-it",  "from-line",  "to-line"};

typedef enum command
{
    STRONG,
    EMPHASIS,
    STRIKE,
    SUPERSCRIPT,
    SUBSCRIPT,
    UNDERLINE,
    WRAPPERS,
    FONT = WRAPPERS,
    SIZE,
    COLOUR,
    TEXT_STYLE,
    TEXT_COMMANDS,
    PARAGRAPH_STYLE = TEXT_COMMANDS,
    ALIGN,
    KEEP,
    HEADING,
    LIST,
    NUMBERED,
    QUOTE,
    BODY,
    COPY,
    PASTE_OVER,  /* What it copies, pasted in its place: the page shows the same. */
    PASTE_BELOW, /* What it copies, pasted at the end of the paragraph below. */
    CUT,
    BACKSPACE,
    DELETE,
    TYPE,
    PASTE,
    ENTER,
    SELECTION_COMMANDS,
    TYPE_FORMATTED = SELECTION_COMMANDS, /* At a caret where Strong and a size are chosen. */
    COMMANDS
} command;

static const char *const command_names[COMMANDS] = {
    "strong", "emphasis",   "strike",      "superscript",   "subscript",       "underline",
    "font",   "size",       "colour",      "text-style",    "paragraph-style", "align",
    "keep",   "heading",    "list",        "numbered",      "quote",           "body-text",
    "copy",   "paste-over", "paste-below", "cut",           "backspace",       "delete",
    "type",   "paste",      "enter",       "type-formatted"};
/* litryn_live_paste_reason, in value order. */
static const char *const paste_names[] = {"none",    "limit", "damaged", "declaration",
                                          "lua",     "file",  "command", "target",
                                          "address", "place", "problem"};

/* litryn_authored_edit_capability, then litryn_live_edit_refusal. */
static const char *const capability_names[] = {
    [LITRYN_AUTHORED_EDIT_CAPABLE] = "capable",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET] = "target",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY] = "body",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION] = "selection",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT] = "replacement",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT] = "malformed-text",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY] = "boundary",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA] = "trivia",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT] = "word-selection",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE] = "profile",
    [LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY] = "creation"};
static const char *const refusal_names[] = {"none",
                                            "cell-boundary",
                                            "profile",
                                            "source",
                                            "caption",
                                            "problem",
                                            [LITRYN_LIVE_EDIT_REFUSAL_HEADING_NAMED] =
                                                "heading-named"};

typedef enum outcome
{
    APPLIED,
    NOTHING, /* Accepted, and nothing changed. */
    UNAVAILABLE,
    REFUSED,
    WRONG, /* Applied, and what it had to keep it did not. */
    OUTCOMES
} outcome;

static const char *const outcome_names[OUTCOMES] = {"applied", "nothing", "unavailable", "refused",
                                                    "wrong"};

static size_t totals[OUTCOMES];
static size_t keys[3];    /* Shift keys: moved, stayed, refused. */
static size_t pressed[2]; /* Presses with Shift: taken, refused. */
static bool table, bytes_shown, listing;

/* What one construct's commands did not do, a line for each command and reason with the selections
 * it was so for: a line of tests/selection_matrix_refusals.txt. */
typedef struct finding
{
    char key[128], places[256];
} finding;

static finding findings[512];
static size_t finding_count;

static bool say(const char *what, const construct *k, const char *where, const char *verb,
                const char *why)
{
    if (table)
    {
        printf("%s\t%s\t%s\t%s\t%s\n", what, k->name, where, verb, why);
    }
    char key[sizeof(findings[0].key)];
    snprintf(key, sizeof(key), "%s | %s | %s | %s | ", k->name, *verb ? verb : "-", what,
             *why ? why : "-");
    size_t i = 0;
    while (i < finding_count && strcmp(findings[i].key, key))
    {
        ++i;
    }
    CHECK(i < sizeof(findings) / sizeof(*findings));
    if (i == finding_count)
    {
        ++finding_count;
        snprintf(findings[i].key, sizeof(findings[i].key), "%s", key);
        findings[i].places[0] = 0;
    }
    char *const places = findings[i].places;
    const size_t used = strlen(places), name = strlen(where);
    if (used >= name && !strcmp(places + used - name, where))
    {
        return true; /* Another caret of the same place. */
    }
    const int n =
        snprintf(places + used, sizeof(findings[i].places) - used, "%s%s", used ? ", " : "", where);
    CHECK(n > 0 && (size_t)n < sizeof(findings[i].places) - used);
    return true;
}

/* The construct's findings are the listed ones, no more and no fewer: those of the run with
 * ligatures are the others and the lines that begin so. */
static bool as_listed(const construct *k, const char *listed)
{
    static const char own[] = "\nligatures: ";
    bool same = true;
    const size_t name = strlen(k->name);
    for (size_t i = 0; i < finding_count; ++i)
    {
        char line[sizeof(own) + sizeof(finding) + 2];
        const int n =
            snprintf(line, sizeof(line), "%s%s%s\n", own, findings[i].key, findings[i].places);
        char *const any = line + sizeof(own) - 2;
        const bool found = n > 0 && ligatures && strstr(listed, line);
        any[0] = '\n';
        if (!found && (n < 0 || !strstr(listed, any)))
        {
            fprintf(stderr, "FAIL not listed:%s", any);
            same = false;
        }
    }
    for (const char *at = strchr(listed, '\n'); at && at[1]; at = strchr(at + 1, '\n'))
    {
        const bool joined = ligatures && !strncmp(at, own, sizeof(own) - 1);
        const char *const line = at + (joined ? sizeof(own) - 1 : 1);
        const size_t length = strcspn(line, "\n");
        if (strncmp(line, k->name, name) || strncmp(line + name, " | ", 3))
        {
            continue;
        }
        bool found = false;
        for (size_t i = 0; i < finding_count && !found; ++i)
        {
            const size_t key = strlen(findings[i].key);
            found = length == key + strlen(findings[i].places) &&
                    !strncmp(line, findings[i].key, key) &&
                    !strncmp(line + key, findings[i].places, length - key);
        }
        if (!found)
        {
            fprintf(stderr, "FAIL listed and no longer so: %.*s\n", (int)length, line);
            same = false;
        }
    }
    return same;
}

/* Writes the words of `text` as they are set: another only with --ligatures, as long. */
static void join_words(char *text)
{
    for (size_t i = 0; ligatures && i < sizeof(joined_words) / sizeof(*joined_words); ++i)
    {
        for (char *at = text; (at = strstr(at, joined_words[i][0]));)
        {
            memcpy(at, joined_words[i][1], strlen(joined_words[i][1]));
        }
    }
}

/* The construct's document in `words`, and in `out` as it is set: the same but for joined_words. */
static bool document_of(const construct *k, char *words, char *out, size_t room)
{
    const int n =
        snprintf(words, room,
                 "\\let(accent: (r: 180, g: 40, b: 40))\n"
                 "\\style(basic, font-family: \"%s\", font-size: 12pt)\n"
                 "\\style(heavy, font-weight: 700)\n\\style(spread, tracking: 0.05em)\n"
                 "\\style(roomy, space-after: 12pt)\n%s"
                 "\\document(style: basic)\n"
                 "\\paginate(t, width: 5in, height: 7in, margin: 0.5in){\n"
                 "\\heading(place){Opening}\n\nLine above here.\n\nalpha beta%s%s%sgamma omega.\n\n"
                 "Line below here.\n}\n",
                 ligatures ? "EB Garamond" : "Tinos", k->head ? k->head : "",
                 k->block ? "\n\n" : " ", k->text, k->block ? "\n\n" : " ");
    CHECK(n > 0 && (size_t)n < room);
    memcpy(out, words, (size_t)n + 1);
    join_words(out);
    return true;
}

static size_t find(const char *text, const char *word)
{
    const char *at = strstr(text, word);
    return at ? (size_t)(at - text) : SIZE_MAX;
}

/* The source byte of the first empty line inside a paragraph: after a break that another or the
 * paragraph's end follows. */
static size_t empty_line(const char *text)
{
    static const char *const breaks[][2] = {
        {"\\newline()", "\\newline()"}, {"\\newline()", "\n"}, {"\u2028", "\u2028"}};
    for (size_t i = 0; i < sizeof(breaks) / sizeof(*breaks); ++i)
    {
        char pair[32];
        snprintf(pair, sizeof(pair), "%s%s", breaks[i][0], breaks[i][1]);
        const size_t at = find(text, pair);
        if (at != SIZE_MAX)
        {
            return at + strlen(breaks[i][0]);
        }
    }
    return SIZE_MAX;
}

/* The source bytes a selection runs between, by the document's `text` in words; false where the
 * construct has no such place. */
static bool ends_of(const construct *k, const char *text, place at, size_t out[2])
{
    const size_t beta = find(text, "beta"), gamma = find(text, "gamma");
    const size_t own = beta + 4 + (k->block ? 2 : 1), past = own + strlen(k->text);
    const size_t one = k->words ? find(text, "kone") : own;
    const size_t two = k->words ? find(text, "ktwo") : own;
    const size_t three = k->words ? find(text, "kthree") + 6 : past;
    const size_t in = ligatures; /* A letter inside the word a selection starts or ends at. */
    switch (at)
    {
        case INSIDE:
            out[0] = two + in;
            out[1] = two + 4 - in;
            return k->words;
        case WHOLE:
            out[0] = one;
            out[1] = three;
            return k->words || !k->block;
        case STARTS_IN:
            out[0] = two + in;
            out[1] = gamma + 5 - in;
            return k->words;
        case ENDS_IN:
            out[0] = beta + in;
            out[1] = two + 4 - in;
            return k->words;
        case SPANS:
            out[0] = beta + in;
            out[1] = gamma + 5 - in;
            return true;
        case FROM_ABOVE:
            out[0] = find(text, "above");
            out[1] = gamma + 5 - in;
            return true;
        case TO_BELOW:
            out[0] = beta + in;
            out[1] = find(text, "below") + 5;
            return true;
        case FROM_IT:
            out[0] = own;
            out[1] = gamma + 5 - in;
            return !k->words;
        case TO_IT:
            out[0] = beta + in;
            out[1] = k->block ? own : past;
            return !k->words;
        case FROM_LINE:
            out[0] = empty_line(text);
            out[1] = find(text, "below") + 5;
            return out[0] != SIZE_MAX;
        case TO_LINE:
            out[0] = find(text, "above");
            out[1] = empty_line(text);
            return out[1] != SIZE_MAX;
        default:
            return false;
    }
}

/* The selection from source byte `ends[0]` to `ends[1]`, each at the caret a click there gives. */
static bool select_bytes(litryn_editor_session *session, const size_t ends[2],
                         litryn_live_edit_target *out)
{
    litryn_live_edit_target from, to;
    return byte_stop(session, ends[0], &from) && byte_stop(session, ends[1], &to) &&
           from.anchor != to.anchor && target_of(session, from.anchor, to.anchor, out);
}

/* The place one character on from the caret at source byte `at`, or one back. */
static bool stop_beside(litryn_editor_session *session, size_t at, bool forward, size_t *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    litryn_live_edit_target caret;
    if (!byte_stop(session, at, &caret) ||
        litryn_editor_session_snapshot(session, &snap) != LITRYN_OK ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_adjacent(snap.interaction, geometry.identity, caret.anchor, forward,
                                    &hit) != LITRYN_OK ||
        hit.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        return false;
    }
    *out = hit.stop.id;
    return true;
}

/* The trial's selection: by its bytes, or with no caret at them (a generated number, a space) by
 * the places beside the text around it; its moving end first when backward. */
static bool select_trial(litryn_editor_session *session, const size_t ends[2], bool backward,
                         litryn_live_edit_target *out)
{
    size_t from = 0, to = 0;
    if (select_bytes(session, ends, out))
    {
        from = out->anchor;
        to = out->focus;
    }
    else if (!ends[0] || !stop_beside(session, ends[0] - 1, true, &from) ||
             !stop_beside(session, ends[1] + 1, false, &to) || from == to)
    {
        return false;
    }
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop a, b;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, from, &a) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, to, &b) != LITRYN_OK)
    {
        return false;
    }
    /* A selection stands in one text: none runs out of a command's body, or into a note. */
    if (!litryn_native_edit_same_text(snap.interaction, from, to))
    {
        return false;
    }
    const bool turned = (a.logical > b.logical) != backward;
    return target_of(session, turned ? to : from, turned ? from : to, out);
}

static const char *cell_kind_name(litryn_native_edit_cell_kind kind)
{
    static const char *const names[] = {"text", "blank", "gap", "break", "hard-line"};
    return names[kind];
}

/* Every character the text shows, cell by cell in the order they stand. */
static size_t shown(litryn_editor_session *session, char *out, size_t room)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    size_t n = 0;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
    {
        return 0;
    }
    for (size_t i = 0; i < geometry.count; ++i)
    {
        litryn_native_edit_cell cell;
        litryn_live_edit_target target;
        size_t length = 0;
        if (litryn_native_edit_read_cell(snap.interaction, i, &cell) == LITRYN_OK &&
            cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER && !cell.suppressed &&
            target_of(session, 2 * i + (cell.rtl ? 1 : 0), 2 * i + (cell.rtl ? 0 : 1), &target) &&
            litryn_editor_session_extract(session, target, out + n, room - n, &length) == LITRYN_OK)
        {
            n += length;
        }
    }
    return n;
}

#define SIXTEEN \
    {.field = LITRYN_PRESENTATION_SIZE, \
     .size = {.absolute = {2, 9, false}, .em = {0, 1, false}}, \
     .unit = LITRYN_PUBLISHING_UNIT_PT}

/* What is chosen at a caret for the text typed there. */
static const litryn_editor_typing_format chosen_formats[] = {
    {.kind = LITRYN_EDITOR_TYPING_MARK, .wrapper = LITRYN_AUTHORED_WRAPPER_STRONG, .on = true},
    {.kind = LITRYN_EDITOR_TYPING_PROPERTY, .property = SIXTEEN}};

/* A command, its value one that no construct's text shows already. */
static litryn_editor_command command_of(command c)
{
    const litryn_editor_command fields = {.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                          .format_visual = true,
                                          .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                          .frame_fields = 1,
                                          .paragraph_length = {{0, 1, false}, {0, 1, false}}};
    litryn_editor_command out = fields;
    switch (c)
    {
        case FONT:
            out.property =
                (litryn_publishing_property_change){.field = LITRYN_PRESENTATION_FAMILY,
                                                    .text = (const unsigned char *)"EB Garamond",
                                                    .length = 11};
            if (ligatures)
            {
                out.property.text = (const unsigned char *)"Tinos";
                out.property.length = 5;
            }
            break;
        case SIZE:
            out.property = (litryn_publishing_property_change)SIXTEEN;
            break;
        case COLOUR:
            out.property =
                (litryn_publishing_property_change){.field = LITRYN_PRESENTATION_COLOR,
                                                    .text = (const unsigned char *)"blue",
                                                    .length = 4};
            break;
        case KEEP:
            out.frame_fields = 2;
            out.paragraph_field = LITRYN_PUBLISHING_KEEP_TOGETHER;
            out.paragraph_choice = 1;
            break;
        case TEXT_STYLE:
        case PARAGRAPH_STYLE:
            out = (litryn_editor_command){.kind = c == TEXT_STYLE ? LITRYN_EDITOR_TEXT_STYLE
                                                                  : LITRYN_EDITOR_PARAGRAPH_STYLE,
                                          .format_visual = true,
                                          .style = c == TEXT_STYLE ? "spread" : "roomy"};
            break;
        case ALIGN:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
                                          .format_visual = true,
                                          .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
                                          .composition_amount = 1};
            break;
        case HEADING:
        case LIST:
        case NUMBERED:
        case QUOTE:
        case BODY:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_PARAGRAPH_KIND,
                                          .format_visual = true,
                                          .paragraph_kind = c == HEADING ? LITRYN_LIVE_KIND_HEADING
                                                            : c == LIST  ? LITRYN_LIVE_KIND_LIST
                                                            : c == NUMBERED
                                                                ? LITRYN_LIVE_KIND_NUMBERED
                                                            : c == QUOTE ? LITRYN_LIVE_KIND_QUOTE
                                                                         : LITRYN_LIVE_KIND_BODY,
                                          .level = c == HEADING ? 2 : 0};
            break;
        case CUT:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_REPLACE_RANGE};
            break;
        case BACKSPACE:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
            break;
        case DELETE:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_DELETE_FORWARD};
            break;
        case TYPE:
        case TYPE_FORMATTED:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                          .typing = 1,
                                          .formats = chosen_formats,
                                          .format_count = c == TYPE ? 0 : 2,
                                          .text = "x",
                                          .length = 1};
            break;
        case PASTE:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                          .text = "one\ntwo",
                                          .length = 7};
            break;
        case ENTER:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                          .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
            break;
        default:
            out = (litryn_editor_command){.kind = LITRYN_EDITOR_SET_FORMAT,
                                          .format_visual = true,
                                          .wrapper = (litryn_authored_wrapper_kind)c};
            break;
    }
    return out;
}

typedef struct trial
{
    litryn_editor_session *session;
    const construct *k;
    const char *source, *words; /* The document, and in words (document_of). */
    size_t length;
    litryn_u64 *sequence;
    size_t ends[2];
    size_t caret;      /* A caret's stop in place of a selection's ends, SIZE_MAX for none. */
    const char *typed; /* What TYPE types there in place of an `x`, or NULL. */
    bool backward;
    char *text, *after;
    size_t shown, problems;
} trial;

enum
{
    SHOWN_ROOM = 4096
};

static litryn_result run(trial *t, litryn_editor_command c, litryn_editor_receipt *receipt)
{
    c.sequence = (*t->sequence)++;
    c.revision = litryn_editor_session_state(t->session).revision;
    c.typing = c.typing ? c.sequence : 0;
    return litryn_editor_session_execute(t->session, &c, receipt);
}

/* What a format had to keep: the characters shown, the selection's text and the mark it set. */
static const char *kept(trial *t, command c, const char *selected, size_t selected_length, bool on)
{
    if (!ready(t->session))
    {
        return "does not lay out";
    }
    if (shown(t->session, t->after, SHOWN_ROOM) != t->shown || memcmp(t->after, t->text, t->shown))
    {
        return "the shown text changed";
    }
    litryn_live_edit_target now;
    char text[SHOWN_ROOM];
    size_t length = 0;
    if (!settled_selection(t->session, &now))
    {
        return "no selection left";
    }
    if (selected_length != SIZE_MAX &&
        (litryn_editor_session_extract(t->session, now, text, sizeof(text), &length) != LITRYN_OK ||
         length != selected_length || memcmp(text, selected, length)))
    {
        return "the selection moved";
    }
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop from, to;
    if (litryn_editor_session_snapshot(t->session, &snap) != LITRYN_OK ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, now.anchor, &from) !=
            LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, now.focus, &to) !=
            LITRYN_OK ||
        (from.logical != to.logical && (from.logical > to.logical) != t->backward))
    {
        return "the selection turned round";
    }
    if (c < WRAPPERS)
    {
        litryn_editor_command q = command_of(c);
        litryn_editor_receipt receipt;
        q.target = now;
        q.revision = litryn_editor_session_state(t->session).revision;
        if (litryn_editor_session_format_query(t->session, &q, &receipt) != LITRYN_OK ||
            receipt.status != LITRYN_OK ||
            receipt.format.state != (on ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_OFF))
        {
            return on ? "does not read on" : "does not read off";
        }
    }
    return NULL;
}

/* `text` without its blanks, `*length` bytes of it. */
static void without_blanks(char *text, size_t *length)
{
    size_t n = 0;
    for (size_t i = 0; i < *length; ++i)
    {
        if (!isspace((unsigned char)text[i]))
        {
            text[n++] = text[i];
        }
    }
    *length = n;
}

/* What an edit at a caret shows, blanks aside (a line break in code shows as one, a space at a
 * line's end as none): the text as it was with `typed` at one place, or after a deletion nothing
 * that was not there. The markup an edit writes is never shown. */
static const char *shows(trial *t, const char *typed, bool deletes)
{
    static char was[SHOWN_ROOM], added[SHOWN_ROOM];
    size_t m = t->shown, n = shown(t->session, t->after, SHOWN_ROOM), length = strlen(typed);
    memcpy(was, t->text, m);
    memcpy(added, typed, length);
    without_blanks(was, &m);
    without_blanks(added, &length);
    without_blanks(t->after, &n);
    if (deletes)
    {
        size_t kept = 0;
        for (size_t i = 0; i < m && kept < n; ++i)
        {
            kept += was[i] == t->after[kept];
        }
        return kept == n ? NULL : "the page shows something new";
    }
    for (size_t at = 0; n == m + length && at <= m; ++at)
    {
        if (!memcmp(t->after, was, at) && !memcmp(t->after + at, added, length) &&
            !memcmp(t->after + at + length, was + at, m - at))
        {
            return NULL;
        }
    }
    return "the page shows other text than was typed";
}

/* The text beside a selection or a caret, of the paragraphs it starts and ends in. */
typedef struct seam
{
    char left[SHOWN_ROOM], right[SHOWN_ROOM];
    size_t left_length, right_length;
    bool blank; /* The selection holds blanks alone. */
} seam;

static bool seam_of(litryn_editor_session *session, litryn_live_edit_target target, seam *out)
{
    native_selection p;
    CHECK(litryn_live_selection_get(session->live, target, &p) == LITRYN_OK);
    const litryn_text_itemization_view *const text = &p.view.records;
    const litryn_text_paragraph first =
        litryn_text_paragraph_get(text, litryn_live_selection_paragraph(&p, p.first_target));
    const litryn_text_paragraph last =
        litryn_text_paragraph_get(text, litryn_live_selection_paragraph(&p, p.last_target));
    const size_t end = p.logical + p.logical_length;
    litryn_text_cursor cursor = {0};
    out->left_length = p.logical - first.logical_start;
    out->right_length = last.logical_start + last.logical_length - end;
    CHECK(out->left_length <= SHOWN_ROOM && out->right_length <= SHOWN_ROOM);
    for (size_t i = 0; i < out->left_length; ++i)
    {
        out->left[i] = (char)litryn_text_byte_at(text, &cursor, first.logical_start + i);
    }
    for (size_t i = 0; i < out->right_length; ++i)
    {
        out->right[i] = (char)litryn_text_byte_at(text, &cursor, end + i);
    }
    out->blank = true;
    for (size_t i = p.logical; i < end; ++i)
    {
        out->blank = out->blank && isspace(litryn_text_byte_at(text, &cursor, i));
    }
    return true;
}

/* Whether the text on both sides of a seam is `left` and then `right`. */
static bool reads(const seam *s, const char *left, size_t left_length, const char *right,
                  size_t right_length)
{
    static char now[2 * SHOWN_ROOM], want[2 * SHOWN_ROOM];
    memcpy(now, s->left, s->left_length);
    memcpy(now + s->left_length, s->right, s->right_length);
    memcpy(want, left, left_length);
    memcpy(want + left_length, right, right_length);
    return s->left_length + s->right_length == left_length + right_length &&
           !memcmp(now, want, left_length + right_length);
}

/* What a deletion leaves beside it (EDITING "The space beside a deletion"): the text of `was`, of a
 * deleted selection without the space that parts nothing now, between two spaces, at an edge or at
 * a mark that closes or opens. Code shows just the characters it holds. */
static const char *spaces_left(trial *t, command c, const seam *was, litryn_live_edit_target caret)
{
    static const char label[] = "Figure 1. ";
    static seam now;
    const size_t two = find(t->words, "ktwo"), in = ligatures;
    const bool within[2] = {t->ends[0] == two + in, t->ends[1] == two + 4 - in};
    const bool code = !strncmp(t->k->name, "verb", 4);
    const bool equation = !strcmp(t->k->name, "equation");
    char l = was->left_length ? was->left[was->left_length - 1] : '\n';
    char r = was->right_length ? was->right[0] : '\n';
    l = code && within[0] ? 'x' : l == '\t' ? '\n' : l;
    r = code && within[1] ? 'x' : r == '\t' ? '\n' : r;
    if (was->left_length == sizeof(label) - 1 && !memcmp(was->left, label, sizeof(label) - 1))
    {
        l = '\n';
    }
    const bool selected = c == CUT;
    if (!seam_of(t->session, caret, &now))
    {
        return "the caret is not read";
    }
    /* The indent of an equation goes with it. */
    const size_t left_length = equation && was->left_length == 1 ? 0 : was->left_length;
    if (equation ? was->right_length == 3
                 : within[0] != within[1] && !strncmp(t->k->name, "table-cell", 10))
    {
        /* The two texts stay apart. */
        const bool blank = l == ' ' && (selected || equation);
        return reads(&now, was->left, was->left_length - blank, "", 0) ||
                       (equation && reads(&now, "\t", 1, was->right, was->right_length))
                   ? NULL
                   : "the text before it shows other spaces";
    }
    /* A space a tab hid shows once the tab is gone. */
    static seam both;
    both = *was;
    const bool freed = !strcmp(t->k->name, "tab") && t->ends[0] == find(t->source, "\\tab") &&
                       both.left_length < SHOWN_ROOM;
    if (freed)
    {
        both.left[both.left_length++] = l = ' ';
    }
    const bool gone = (selected || freed) && (l == ' ' ? strchr(" \n.)]}", r) != NULL
                                                       : r == ' ' && strchr("\n([{", l) != NULL);
    const bool first = gone && l != ' ';
    return reads(&now, both.left, left_length + freed - (gone && !first), was->right + first,
                 was->right_length - first)
               ? NULL
               : "the page shows other spaces";
}

/* What keeps the text typed next at a caret, with the chosen formats or as the caret stands, from
 * being Strong and 16pt, as the toolbar reads it; NULL for nothing. */
static const char *caret_lacks(litryn_editor_session *session, litryn_live_edit_target caret,
                               bool chosen)
{
    const litryn_editor_command read = {
        .target = caret, .typing = 1, .formats = chosen_formats, .format_count = chosen ? 2 : 0};
    litryn_vector json;
    if (litryn_editor_session_paragraph_fields(session, &read, 65536, &json) != LITRYN_OK ||
        litryn_vector_append(&json, "", 1) != LITRYN_OK)
    {
        litryn_vector_destroy(&json);
        return "the caret is not read";
    }
    const char *const text = strstr(json.data, "\"text\":{");
    const char *const marks = text ? strstr(text, "\"marks\":") : NULL;
    const char *const refused = text ? strstr(text, "\"refused\":") : NULL;
    const size_t reason = refused ? strtoul(refused + 10, NULL, 10) : 0;
    const bool strong =
        marks && strtoul(marks + 8, NULL, 10) & (1u << LITRYN_AUTHORED_WRAPPER_STRONG);
    const bool sized = strong && strstr(text, "\"font-size\":\"16pt\"");
    litryn_vector_destroy(&json);
    return reason && reason < sizeof(capability_names) / sizeof(*capability_names)
               ? capability_names[reason]
           : refused ? "problem"
           : !text   ? "no text is typed here"
           : !strong ? "the text typed there is not strong"
           : !sized  ? "the text typed there is not 16pt"
                     : NULL;
}

static bool unchanged(const trial *t)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->session, &length);
    return length == t->length && !memcmp(bytes, t->source, length);
}

/* The source as it was, its body in a literal group in braces or not. */
static bool as_before(const trial *t)
{
    size_t i = 0;
    while (i < sizeof(braced) / sizeof(*braced) && strcmp(braced[i].name, t->k->name))
    {
        ++i;
    }
    if (i == sizeof(braced) / sizeof(*braced) || unchanged(t))
    {
        return unchanged(t);
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(t->session, &length);
    char text[128];
    const size_t written = (size_t)snprintf(text, sizeof(text), "%s", braced[i].text);
    join_words(text);
    const size_t at = find(t->words, t->k->text);
    const size_t rest = t->length - at - strlen(t->k->text);
    return length == at + written + rest && !memcmp(bytes, t->source, at) &&
           !memcmp(bytes + at, text, written) &&
           !memcmp(bytes + at + written, t->source + t->length - rest, rest);
}

/* The problems the document has, as the editor lists them. */
static size_t problems_of(litryn_editor_session *session)
{
    litryn_live_report report;
    litryn_editor_problem found[64];
    return litryn_editor_session_prepare(session, &report) == LITRYN_OK
               ? litryn_editor_session_problems_from(session, &report, 0, found, 64)
               : SIZE_MAX;
}

/* What the selection copies, pasted over it or below: with its source in the document, no problem
 * more than before, and over itself the same text shown. */
static bool try_pasted(trial *t, const char *where, command c, litryn_live_edit_target target,
                       const char *text, size_t length)
{
    litryn_vector source = {0};
    CHECK(litryn_vector_init(&source, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const litryn_result copied = litryn_editor_session_copy_source(t->session, target, &source);
    const size_t below = find(t->source, "Line below");
    if (copied != LITRYN_OK || (!length && !source.length) ||
        (c == PASTE_BELOW && !byte_stop(t->session, below + strlen("Line below"), &target)))
    {
        const outcome o = copied != LITRYN_OK ? REFUSED : NOTHING;
        ++totals[o];
        (void)say(outcome_names[o], t->k, where, command_names[c],
                  copied != LITRYN_OK ? litryn_result_string(copied) : "nothing is copied");
        litryn_vector_destroy(&source);
        return true;
    }
    litryn_editor_receipt receipt;
    litryn_editor_command q = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .target = target,
                               .text = text,
                               .length = length,
                               .source = source.data,
                               .source_length = source.length};
    CHECK(run(t, q, &receipt) == LITRYN_OK);
    const bool committed = receipt.status == LITRYN_OK && receipt.update.committed;
    outcome o = receipt.status != LITRYN_OK ? REFUSED
                : receipt.paste.reason      ? UNAVAILABLE
                                            : APPLIED; /* Or the bytes as they were. */
    const char *why = o == REFUSED       ? litryn_result_string(receipt.status)
                      : o == UNAVAILABLE ? paste_names[receipt.paste.reason]
                                         : "";
    if (committed)
    {
        litryn_live_edit_target caret;
        why = !ready(t->session)                       ? "does not lay out"
              : !settled_selection(t->session, &caret) ? "no caret left"
              : problems_of(t->session) > t->problems  ? "adds a problem"
              : c == PASTE_OVER && o == APPLIED && source.length &&
                      (shown(t->session, t->after, SHOWN_ROOM) != t->shown ||
                       memcmp(t->text, t->after, t->shown) != 0)
                  ? "the page shows other text"
                  : why;
        o = o == APPLIED && *why ? WRONG : o;
    }
    ++totals[o];
    if (o != APPLIED)
    {
        (void)say(outcome_names[o], t->k, where, command_names[c], why);
    }
    if ((o == WRONG && table) || (o == APPLIED && bytes_shown))
    {
        size_t bytes_length = 0;
        const char *bytes = (const char *)litryn_editor_session_bytes(t->session, &bytes_length);
        const char *from = strstr(bytes, "Line above");
        fprintf(stderr, "%s %s %s: %s: [%.*s] %.*s\n", t->k->name, where, command_names[c], why,
                (int)source.length, source.length ? (const char *)source.data : "",
                from ? (int)(bytes_length - (size_t)(from - bytes)) : (int)bytes_length,
                from ? from : bytes);
    }
    litryn_vector_destroy(&source);
    if (committed)
    {
        CHECK(run(t, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    CHECK(bytes_are(t->session, t->source));
    return true;
}

/* What the toolbar and the menus read of a paragraph kind before its command, held to what the
 * command does: whether a paragraph can be made it, and whether each is it already. */
static bool kind_foretold(const litryn_live_paragraph_kinds *read, const litryn_editor_command *q,
                          const litryn_editor_receipt *receipt)
{
    const bool can = read->can >> q->paragraph_kind & 1u;
    const bool now = read->now >> q->paragraph_kind & 1u;
    const bool is = receipt->format.state == LITRYN_LIVE_FORMAT_ON;
    return can == (receipt->status == LITRYN_OK) &&
           (!can || q->paragraph_kind == LITRYN_LIVE_KIND_QUOTE ||
            (now && (!q->level || q->level == read->level)) == is);
}

/* One command over the trial's selection; the bytes are as they were after it. */
static bool try_command(trial *t, const char *where, command c)
{
    litryn_live_edit_target target;
    CHECK(ready(t->session) &&
          (t->caret != SIZE_MAX ? target_of(t->session, t->caret, t->caret, &target)
                                : select_trial(t->session, t->ends, t->backward, &target)));
    char selected[SHOWN_ROOM];
    size_t selected_length = 0;
    const litryn_result copied = litryn_editor_session_extract(t->session, target, selected,
                                                               sizeof(selected), &selected_length);
    if (c == COPY)
    {
        const outcome o = copied == LITRYN_OK ? APPLIED : REFUSED;
        ++totals[o];
        if (o != APPLIED)
        {
            (void)say(outcome_names[o], t->k, where, command_names[c],
                      litryn_result_string(copied));
        }
        return true;
    }
    if (c == PASTE_OVER || c == PASTE_BELOW)
    {
        return copied != LITRYN_OK || try_pasted(t, where, c, target, selected, selected_length);
    }
    litryn_editor_command q = command_of(c);
    litryn_editor_receipt receipt;
    q.target = target;
    if (c == TYPE && t->typed)
    {
        q.text = t->typed;
        q.length = strlen(t->typed);
    }
    const char *const lacks = c == TYPE_FORMATTED ? caret_lacks(t->session, target, true) : NULL;
    static seam beside;
    const bool deleted = t->caret == SIZE_MAX && (c == CUT || c == BACKSPACE || c == DELETE);
    CHECK(!deleted || seam_of(t->session, target, &beside));
    const bool kind = q.kind == LITRYN_EDITOR_PARAGRAPH_KIND;
    litryn_live_paragraph_kinds kinds = {0};
    CHECK(!kind || litryn_live_paragraph_kinds_get(t->session->live, target, &kinds) == LITRYN_OK);
    unsigned states[2] = {LITRYN_AUTHORED_EDIT_WRAPPER_ON, LITRYN_AUTHORED_EDIT_WRAPPER_OFF};
    size_t steps = 1, undos = 0;
    bool plain = false; /* None of the selected text shows the mark. */
    if (c < WRAPPERS)
    {
        q.revision = litryn_editor_session_state(t->session).revision;
        const litryn_result asked = litryn_editor_session_format_query(t->session, &q, &receipt);
        if (asked != LITRYN_OK)
        {
            ++totals[REFUSED];
            (void)say(outcome_names[REFUSED], t->k, where, command_names[c], "the query fails");
            return true;
        }
        const litryn_live_format_info info = receipt.format;
        if (receipt.status != LITRYN_OK || !(info.set_on || info.set_off))
        {
            ++totals[UNAVAILABLE];
            (void)say(outcome_names[UNAVAILABLE], t->k, where, command_names[c],
                      receipt.status != LITRYN_OK ? litryn_result_string(receipt.status)
                                                  : capability_names[info.reason]);
            return true;
        }
        if (info.state == LITRYN_LIVE_FORMAT_ON)
        {
            states[0] = LITRYN_AUTHORED_EDIT_WRAPPER_OFF;
            states[1] = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
        }
        plain = info.state == LITRYN_LIVE_FORMAT_OFF;
        if (plain && (c == SUPERSCRIPT || c == SUBSCRIPT))
        {
            /* A script takes the other one's place: that is gone when it goes. */
            q.wrapper = (litryn_authored_wrapper_kind)(c == SUPERSCRIPT ? SUBSCRIPT : SUPERSCRIPT);
            CHECK(litryn_editor_session_format_query(t->session, &q, &receipt) == LITRYN_OK);
            plain = receipt.format.state == LITRYN_LIVE_FORMAT_OFF;
            q.wrapper = (litryn_authored_wrapper_kind)c;
        }
        steps = 2;
    }
    for (size_t step = 0; step < steps; ++step)
    {
        const bool on = states[step] == LITRYN_AUTHORED_EDIT_WRAPPER_ON;
        const char *const verb = c < WRAPPERS ? (on ? "on" : "off") : "";
        char name[48];
        snprintf(name, sizeof(name), "%s%s%s", command_names[c], *verb ? " " : "", verb);
        q.wrapper_state = (litryn_authored_edit_wrapper_state)states[step];
        if (run(t, q, &receipt) != LITRYN_OK)
        {
            ++totals[REFUSED];
            (void)say(outcome_names[REFUSED], t->k, where, name, "the command fails");
            break;
        }
        outcome o = receipt.status != LITRYN_OK ? REFUSED
                    : receipt.update.committed  ? APPLIED
                                                : NOTHING;
        const char *why = "";
        if (o == REFUSED)
        {
            why = receipt.edit_refusal    ? refusal_names[receipt.edit_refusal]
                  : receipt.format.reason ? capability_names[receipt.format.reason]
                                          : litryn_result_string(receipt.status);
        }
        else if (o == APPLIED)
        {
            ++undos;
            if (c < TEXT_COMMANDS)
            {
                why = kept(t, c, selected, copied == LITRYN_OK ? selected_length : SIZE_MAX, on);
                /* A mark put on text showing none of it, and taken off, leaves the bytes as
                 * written. */
                if (!why && step && plain && !as_before(t))
                {
                    why = "the source is not as before the mark";
                }
                o = why ? WRONG : APPLIED;
            }
            else if (!ready(t->session))
            {
                why = "does not lay out";
                o = WRONG;
            }
            else if (c >= CUT && !settled_selection(t->session, &target))
            {
                why = "no caret left";
                o = WRONG;
            }
            else if (deleted && !beside.blank)
            {
                why = spaces_left(t, c, &beside, target);
                o = why ? WRONG : APPLIED;
                why = why ? why : "";
            }
            else if (t->caret != SIZE_MAX && c >= CUT)
            {
                /* Typing goes on as the text typed before it, or plain where that takes no format.
                 */
                why = shows(t, q.text ? q.text : "", c == BACKSPACE || c == DELETE);
                why = why || c != TYPE_FORMATTED || lacks ? why
                                                          : caret_lacks(t->session, target, false);
                o = why ? WRONG : lacks ? UNAVAILABLE : APPLIED;
                why = why ? why : lacks ? lacks : "";
            }
        }
        if (kind && !kind_foretold(&kinds, &q, &receipt))
        {
            o = WRONG;
            why = "the kinds read before it say otherwise";
        }
        /* The first key beside an object standing apart selects it, and Body Text has something to
         * do at a heading, a title or a quote alone. */
        const bool done = o == NOTHING && (receipt.has_selection || c == BODY);
        ++totals[done ? APPLIED : o];
        if (o != APPLIED && !done)
        {
            (void)say(outcome_names[o], t->k, where, name, why);
        }
        if ((o == WRONG && table) || (o == APPLIED && bytes_shown))
        {
            size_t length = 0;
            const unsigned char *bytes = litryn_editor_session_bytes(t->session, &length);
            const char *from = strstr((const char *)bytes, "Line above");
            fprintf(stderr, "%s %s %s: %s: %.*s\n", t->k->name, where, name, why,
                    from ? (int)(length - (size_t)(from - (const char *)bytes)) : (int)length,
                    from ? from : (const char *)bytes);
        }
        if (o != APPLIED || step + 1 == steps || !settled_selection(t->session, &q.target))
        {
            break;
        }
    }
    for (; undos; --undos)
    {
        CHECK(run(t, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    CHECK(bytes_are(t->session, t->source));
    return true;
}

typedef enum shift_key
{
    KEY_LEFT,
    KEY_RIGHT,
    KEY_UP,
    KEY_DOWN,
    KEY_HOME,
    KEY_END,
    KEY_WORD_LEFT,
    KEY_WORD_RIGHT,
    KEY_PARAGRAPH_UP,
    KEY_PARAGRAPH_DOWN,
    SHIFT_KEYS
} shift_key;

static const char *const key_names[SHIFT_KEYS] = {"Left",    "Right",    "Up",        "Down",
                                                  "Home",    "End",      "Ctrl+Left", "Ctrl+Right",
                                                  "Ctrl+Up", "Ctrl+Down"};

/* The place a Shift key moves a selection's end to, as the page asks for it. */
static litryn_result key_move(const litryn_native_edit *edit, litryn_inspection_identity id,
                              shift_key key, size_t from, litryn_i64 x, litryn_native_edit_hit *hit)
{
    switch (key)
    {
        case KEY_HOME:
        case KEY_END:
            return litryn_native_edit_line_edge(edit, id, from, key == KEY_END, hit);
        case KEY_WORD_LEFT:
        case KEY_WORD_RIGHT:
            return litryn_native_edit_word_move(edit, id, from,
                                                key == KEY_WORD_RIGHT
                                                    ? LITRYN_NATIVE_EDIT_WORD_FORWARD
                                                    : LITRYN_NATIVE_EDIT_WORD_BACKWARD,
                                                hit);
        case KEY_PARAGRAPH_UP:
        case KEY_PARAGRAPH_DOWN:
            return litryn_native_edit_paragraph_step(edit, id, from, key == KEY_PARAGRAPH_DOWN,
                                                     hit);
        default:
            return litryn_native_edit_move(edit, id, from, (litryn_native_edit_direction)key, x,
                                           hit);
    }
}

/* Whether a key that moves no more has come to its text's edge on that side, or to the edge's line
 * where it goes by lines. */
static bool at_edge(const litryn_native_edit *edit, litryn_inspection_identity id, shift_key key,
                    size_t focus)
{
    const bool lines = key == KEY_UP || key == KEY_DOWN;
    const bool end =
        key == KEY_RIGHT || key == KEY_DOWN || key == KEY_WORD_RIGHT || key == KEY_PARAGRAPH_DOWN;
    litryn_native_edit_stop at;
    litryn_native_edit_hit edge;
    CHECK(litryn_native_edit_stop_get(edit, id, focus, &at) == LITRYN_OK &&
          litryn_native_edit_text_edge(edit, id, focus, end, &edge) == LITRYN_OK &&
          edge.outcome == LITRYN_NATIVE_EDIT_CARET);
    return key == KEY_HOME || key == KEY_END ||
           (lines ? at.line == edge.stop.line : at.logical == edge.stop.logical);
}

/* Each Shift key from each place a caret stands, then held until it moves no more, at the text's
 * edge: every step leaves a selection the page can show. */
static bool shift_keys(litryn_editor_session *session, const construct *k)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(ready(session) && litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    const litryn_native_edit *edit = snap.interaction;
    for (size_t anchor = 0; anchor < 2 * geometry.count; ++anchor)
    {
        litryn_native_edit_stop start;
        if (litryn_native_edit_stop_get(edit, geometry.identity, anchor, &start) != LITRYN_OK)
        {
            continue;
        }
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(edit, anchor / 2, &cell) == LITRYN_OK);
        for (unsigned key = 0; key < SHIFT_KEYS; ++key)
        {
            size_t focus = anchor;
            for (size_t held = 0; held < 2 * geometry.count + 2; ++held)
            {
                litryn_native_edit_hit hit = {0};
                size_t work = 0;
                const litryn_result moved =
                    key_move(edit, geometry.identity, (shift_key)key, focus, start.x, &hit);
                const char *why = moved != LITRYN_OK                            ? "move refused"
                                  : hit.outcome == LITRYN_NATIVE_EDIT_AMBIGUOUS ? "ambiguous"
                                  : hit.outcome == LITRYN_NATIVE_EDIT_CARET &&
                                          !litryn_native_edit_same_text(edit, anchor, hit.stop.id)
                                      ? "another text"
                                      : NULL;
                if (!why && (hit.outcome == LITRYN_NATIVE_EDIT_NONE || hit.stop.id == focus))
                {
                    if (at_edge(edit, geometry.identity, (shift_key)key, focus))
                    {
                        ++keys[1];
                        break;
                    }
                    why = "stops short";
                }
                if (!why && litryn_native_edit_range_stands(edit, geometry.identity, anchor,
                                                            hit.stop.id, &work) != LITRYN_OK)
                {
                    why = "no such range";
                }
                if (why)
                {
                    ++keys[2];
                    char where[64];
                    snprintf(where, sizeof(where), "%s cell, %s", cell_kind_name(cell.kind),
                             held ? "held" : "first press");
                    (void)say("key", k, where, key_names[key], why);
                    break;
                }
                ++keys[0];
                focus = hit.stop.id;
            }
        }
    }
    return true;
}

/* A press with Shift in each line of the page, near its start, in the middle and near its end, from
 * each place a caret stands: it finds a place of that caret's text, and the page can show the
 * selection to it and the one back. */
static bool presses(litryn_editor_session *session, const construct *k)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(ready(session) && litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    CHECK(litryn_native_inspection_prepare((litryn_native_inspection *)snap.inspection) ==
              LITRYN_OK &&
          litryn_native_edit_prepare((litryn_native_edit *)snap.interaction, true, true) ==
              LITRYN_OK);
    size_t scratch[64], components[64], page = 0, work = 0;
    const litryn_native_pointer pointer = {.view = snap.inspection,
                                           .edit = snap.interaction,
                                           .identity = geometry.identity,
                                           .scratch = {scratch, 64},
                                           .components = components,
                                           .capacity = 64};
    for (size_t anchor = 0; anchor < 2 * geometry.count; ++anchor)
    {
        litryn_native_edit_stop start;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, anchor, &start) !=
            LITRYN_OK)
        {
            continue;
        }
        for (size_t press = 0; press < 3 * geometry.lines; ++press)
        {
            litryn_line_box line;
            litryn_native_pointed found = {0};
            CHECK(litryn_native_edit_line_box(snap.interaction, press / 3, &page, &line) ==
                  LITRYN_OK);
            const litryn_i64 part = (litryn_i64)(1 + 3 * (press % 3));
            const litryn_native_point at = {.page = line.page,
                                            .x = line.left + (line.right - line.left) / 8 * part,
                                            .y = line.top + (line.bottom - line.top) / 2,
                                            .frame = SIZE_MAX,
                                            .nearest = true,
                                            .within = anchor};
            const litryn_result asked = litryn_native_pointer_find(&pointer, at, &found);
            const size_t focus = found.caret.stop.id;
            const char *const why =
                asked != LITRYN_OK || found.caret.outcome != LITRYN_NATIVE_EDIT_CARET
                    ? "no place found"
                : focus != anchor &&
                        (litryn_native_edit_range_stands(snap.interaction, geometry.identity,
                                                         anchor, focus, &work) != LITRYN_OK ||
                         litryn_native_edit_range_stands(snap.interaction, geometry.identity, focus,
                                                         anchor, &work) != LITRYN_OK)
                    ? "no such range"
                    : NULL;
            ++pressed[why != NULL];
            if (why)
            {
                litryn_native_edit_cell cell;
                char where[64];
                CHECK(litryn_native_edit_read_cell(snap.interaction, anchor / 2, &cell) ==
                      LITRYN_OK);
                snprintf(where, sizeof(where), "%s cell", cell_kind_name(cell.kind));
                (void)say("key", k, where, "press", why);
            }
        }
    }
    return true;
}

/* Each stop of the page is a caret the session takes, at a place of the source: a text a command
 * makes, a list's marker or a contents' entry has none. And at a caret anywhere, an empty line's
 * too, formats can be chosen for the text typed next. */
static bool carets(litryn_editor_session *session, const construct *k)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(ready(session) && litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t at = 0; at < 2 * geometry.count; ++at)
    {
        litryn_live_edit_target caret;
        if (!target_of(session, at, at, &caret))
        {
            continue;
        }
        native_selection proved;
        CHECK(litryn_live_selection_get(session->live, caret, &proved) == LITRYN_OK &&
              proved.source.start < proved.view.identity.source_length);
        const char *const lacks = caret_lacks(session, caret, true);
        ++totals[lacks ? UNAVAILABLE : APPLIED];
        if (lacks)
        {
            (void)say(outcome_names[UNAVAILABLE], k, "caret", command_names[TYPE_FORMATTED], lacks);
        }
    }
    return true;
}

/* Typing, a paste, Enter, Backspace and Delete at each caret in and beside the construct leave a
 * document that lays out, shows what was typed and nothing else new, and has a caret in it, one
 * Undo step each. */
static bool caret_edits(trial *t)
{
    static const command edits[] = {BACKSPACE, DELETE, TYPE, TYPE_FORMATTED, PASTE, ENTER};
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(ready(t->session) && litryn_editor_session_snapshot(t->session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    litryn_live_edit_target from, to;
    CHECK(byte_stop(t->session, find(t->words, "beta"), &from) &&
          byte_stop(t->session, find(t->words, "gamma") + 5, &to));
    for (size_t at = from.anchor; at <= to.anchor; ++at)
    {
        litryn_live_edit_target target;
        CHECK(ready(t->session));
        if (!target_of(t->session, at, at, &target))
        {
            continue;
        }
        t->caret = at;
        for (size_t c = 0; c < sizeof(edits) / sizeof(*edits); ++c)
        {
            CHECK(try_command(t, "caret", edits[c]));
        }
    }
    /* What reads as markup elsewhere is text when typed at the construct's edges. */
    static const char *const marks[] = {"(", ")", "[", "]",  "{", "}",
                                        "-", ".", "|", "\\", "^", "'"};
    const size_t own = find(t->words, "beta") + 4 + (t->k->block ? 2 : 1);
    const size_t edges[] = {own, own + strlen(t->k->text)};
    for (size_t e = 0; e < sizeof(edges) / sizeof(*edges); ++e)
    {
        CHECK(ready(t->session));
        if (!byte_stop(t->session, edges[e], &from))
        {
            continue;
        }
        t->caret = from.anchor;
        for (size_t m = 0; m < sizeof(marks) / sizeof(*marks); ++m)
        {
            char where[32];
            snprintf(where, sizeof(where), "%s, %s", e ? "after" : "before", marks[m]);
            t->typed = marks[m];
            CHECK(try_command(t, where, TYPE));
        }
        t->typed = NULL;
    }
    t->caret = SIZE_MAX;
    return true;
}

static bool matrix_of(const construct *k, const char *listed)
{
    finding_count = 0;
    static char words[8192], source[8192], text[SHOWN_ROOM], after[SHOWN_ROOM];
    CHECK(document_of(k, words, source, sizeof(source)));
    litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 4130, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    if (!ready(session))
    {
        fprintf(stderr, "FAIL %s does not lay out:\n%s", k->name, source);
        return false;
    }
    litryn_u64 sequence = 1;
    if (!litryn_editor_session_trusted(session))
    {
        const litryn_editor_command trust = {.sequence = sequence++,
                                             .revision =
                                                 litryn_editor_session_state(session).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && ready(session));
    }
    trial t = {.session = session,
               .k = k,
               .source = source,
               .words = words,
               .length = strlen(source),
               .sequence = &sequence,
               .caret = SIZE_MAX,
               .text = text,
               .after = after,
               .shown = shown(session, text, sizeof(text)),
               .problems = problems_of(session)};
    CHECK(shift_keys(session, k) && presses(session, k) && carets(session, k) && caret_edits(&t));
    for (unsigned at = 0; at < PLACES; ++at)
    {
        litryn_live_edit_target target;
        if (!ends_of(k, words, (place)at, t.ends))
        {
            continue;
        }
        CHECK(ready(session));
        if (!select_trial(session, t.ends, false, &target))
        {
            (void)say("unselectable", k, place_names[at], "", "");
            continue;
        }
        for (unsigned turn = 0; turn < 2; ++turn)
        {
            char where[32];
            t.backward = turn != 0;
            snprintf(where, sizeof(where), "%s%s", turn ? "backward " : "", place_names[at]);
            for (unsigned c = 0; c < SELECTION_COMMANDS; ++c)
            {
                CHECK(try_command(&t, where, (command)c));
            }
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    for (size_t i = 0; listing && i < finding_count; ++i)
    {
        printf("%s%s\n", findings[i].key, findings[i].places);
    }
    return listing || as_listed(k, listed);
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_vector stix = {0};
    if (!read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                      &stix))
    {
        return 1;
    }
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    size_t shard = 1, shards = 1;
    const char *only = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--table"))
            table = true;
        else if (!strcmp(argv[i], "--list"))
            listing = true;
        else if (!strcmp(argv[i], "--bytes"))
            bytes_shown = true;
        else if (!strcmp(argv[i], "--ligatures"))
            ligatures = true;
        else if (!strcmp(argv[i], "--shard") && i + 1 < argc)
            sscanf(argv[++i], "%zu/%zu", &shard, &shards);
        else
            only = argv[i];
    }
    litryn_vector listed = {0};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/selection_matrix_refusals.txt", &listed));
    CHECK(litryn_vector_push(&listed, "", 1) == LITRYN_OK);
    bool passed = true;
    for (size_t i = 0; i < CONSTRUCTS; ++i)
    {
        if (only ? !strcmp(only, constructs[i].name) : i % shards == shard - 1)
        {
            passed = matrix_of(&constructs[i], listed.data) && passed;
        }
    }
    fprintf(listing ? stderr : stdout,
            "selections: %zu applied, %zu nothing to do, %zu unavailable, %zu refused, %zu wrong; "
            "Shift keys: %zu moved, %zu stayed, %zu refused; presses: %zu taken, %zu refused\n",
            totals[APPLIED], totals[NOTHING], totals[UNAVAILABLE], totals[REFUSED], totals[WRONG],
            keys[0], keys[1], keys[2], pressed[0], pressed[1]);
    litryn_vector_destroy(&listed);
    litryn_vector_destroy(&stix);
    session_families_close(faces);
    litryn_font_opentype_destroy(session_native.fonts);
    return passed ? 0 : 1;
}
