/* The formats of selected text in the editor session (EDITING "Formatting"), over the evaluated
 * text with its styles and built-in looks: what each change writes (tests/selected_formats.txt),
 * what random texts show before and after random changes, and what the fields say of selected text
 * (EDITOR_APP "Values of selected text"). */
#include "editor_session_internal.h"
#include "live_session_internal.h"
#include "live_session_text_formats.h"
#include "publication_compile.h"
#include "test_editor_session.h"
#include "test_marked_commands.h"
#include "test_session_families.h"

#include <ctype.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static litryn_presentation_property named_property(const char *name, size_t length)
{
    size_t k = 0;
    for (const char *p; (p = litryn_property_name(LITRYN_PROPERTY_TEXT, k)) &&
                        (strlen(p) != length || memcmp(p, name, length));)
    {
        ++k;
    }
    return (litryn_presentation_property)k;
}

static litryn_quantity_length points(unsigned count)
{
    unsigned a = count;
    unsigned b = 72;
    while (b)
    {
        const unsigned rest = a % b;
        a = b;
        b = rest;
    }
    return (litryn_quantity_length){{count / a, 72 / a, false}, {0, 1, false}};
}

/* What is asked, as "strong on", "style big", "font-size 20pt" and "font-size emptied". */
static litryn_editor_command asked_command(const char *asked, size_t length)
{
    static const char *const marks[] = {"strong",      "emphasis",  "strike",
                                        "superscript", "subscript", "underline"};
    static const litryn_authored_wrapper_kind kinds[] = {
        LITRYN_AUTHORED_WRAPPER_STRONG,    LITRYN_AUTHORED_WRAPPER_EMPHASIS,
        LITRYN_AUTHORED_WRAPPER_STRIKE,    LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT,
        LITRYN_AUTHORED_WRAPPER_SUBSCRIPT, LITRYN_AUTHORED_WRAPPER_UNDERLINE};
    static char value[64]; /* The command borrows it until the next one is asked. */
    const char *const space = memchr(asked, ' ', length);
    const size_t name = (size_t)(space - asked);
    snprintf(value, sizeof(value), "%.*s", (int)(length - name - 1), space + 1);
    for (size_t k = 0; k < COUNT(marks); ++k)
    {
        if (strlen(marks[k]) == name && !memcmp(marks[k], asked, name))
        {
            return (litryn_editor_command){.kind = LITRYN_EDITOR_SET_FORMAT,
                                           .wrapper = kinds[k],
                                           .wrapper_state = strcmp(value, "on")
                                                                ? LITRYN_AUTHORED_EDIT_WRAPPER_OFF
                                                                : LITRYN_AUTHORED_EDIT_WRAPPER_ON};
        }
    }
    if (name == 5 && !memcmp(asked, "style", name))
    {
        return (litryn_editor_command){.kind = LITRYN_EDITOR_TEXT_STYLE, .style = value};
    }
    litryn_publishing_property_change property = {.field = named_property(asked, name),
                                                  .inherit = !strcmp(value, "emptied")};
    if (property.field == LITRYN_PRESENTATION_SIZE && !property.inherit)
    {
        property.size = points((unsigned)strtoul(value, NULL, 10));
        property.unit = LITRYN_PUBLISHING_UNIT_PT;
    }
    else if (!property.inherit)
    {
        property.text = (const unsigned char *)value;
        property.length = strlen(value);
    }
    return (litryn_editor_command){.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                   .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                   .frame_fields = 1,
                                   .property = property};
}

/* Asks it of the selected words, which stay selected; *wrote whether it changed the source,
 * *refused whether they cannot take it. */
static bool ask(document *d, const char *asked, size_t length, bool *wrote, bool *refused)
{
    litryn_editor_command c = asked_command(asked, length);
    c.format_visual = true;
    CHECK(selected(d, &c.target) || ends_selected(d, &c.target));
    litryn_editor_receipt receipt;
    CHECK(execute(d, c, &receipt));
    *refused = receipt.status != LITRYN_OK || receipt.format.reason;
    *wrote = receipt.update.committed;
    CHECK(!*wrote || !*refused);
    if (receipt.has_selection)
    {
        d->from = receipt.selection_from;
        d->to = receipt.selection_to;
    }
    return true;
}

/* Whether the page shows those words selected still. */
static bool stays_selected(const document *d)
{
    litryn_live_edit_target at;
    native_selection p;
    return settled_selection(d->session, &at) &&
           litryn_live_selection_get(d->session->live, at, &p) == LITRYN_OK &&
           p.source.start == d->from && p.source.start + p.source.length == d->to;
}

/* What a text shows ------------------------------------------------------------------------ */

/* The values of one letter's text that these tests change or look at. */
typedef struct letter_values
{
    litryn_quantity_length size;
    litryn_quantity_rational tracking;
    unsigned weight, style, lines, script;
    litryn_u32 color;
    char family[64];
} letter_values;

/* A text's characters in their order, and what each shows: its letters, each the only one of its
 * kind, its spaces, `~` one that is a line ending in the source, and `\n` where a \\newline is. */
typedef struct shown_text
{
    char letters[256];
    size_t count;
    letter_values of[256]; /* By letter, or byte of a soft hyphen. */
    letter_values at[256]; /* By place. */
} shown_text;

enum
{
    SIZE = 1,
    TRACKING = 2,
    WEIGHT = 4,
    STYLE = 8,
    UNDERLINE = 16,
    STRIKE = 32,
    SCRIPT = 64,
    COLOR = 128,
    FAMILY = 256
};

/* The values two letters show otherwise. */
static unsigned values_apart(const letter_values *a, const letter_values *b)
{
    const unsigned lines = a->lines ^ b->lines;
    return (litryn_quantity_length_same(a->size, b->size) ? 0u : SIZE) |
           (litryn_quantity_rational_same(a->tracking, b->tracking) ? 0u : TRACKING) |
           (a->weight == b->weight ? 0u : WEIGHT) | (a->style == b->style ? 0u : STYLE) |
           (lines & LITRYN_TYPOGRAPHY_UNDERLINE ? UNDERLINE : 0u) |
           (lines & LITRYN_TYPOGRAPHY_STRIKE ? STRIKE : 0u) |
           (a->script == b->script ? 0u : SCRIPT) | (a->color == b->color ? 0u : COLOR) |
           (strcmp(a->family, b->family) ? FAMILY : 0u);
}

static bool text_shown(document *d, shown_text *out)
{
    litryn_live_edit_target target;
    native_selection proof;
    CHECK(selected(d, &target) || ends_selected(d, &target));
    CHECK(litryn_live_selection_get(d->session->live, target, &proof) == LITRYN_OK);
    const litryn_evaluated_snapshot *const view = &proof.view;
    size_t length;
    const unsigned char *const source = litryn_editor_session_bytes(d->session, &length);
    *out = (shown_text){0};
    litryn_text_cursor bytes = {0};
    litryn_live_text_walk walk = litryn_live_text_walk_start(view, 0, view->text_length, false);
    for (litryn_text_mapping m; litryn_live_text_walk_next(&walk, &m);)
    {
        const litryn_typography_context *const c = litryn_evaluated_context(view, m.context);
        CHECK(c && c->values);
        for (size_t k = 0; m.role == LITRYN_TEXT_ITEM_TEXT && k < m.logical_length; ++k)
        {
            const unsigned char letter =
                *litryn_text_bytes_at(&view->records, &bytes, m.logical_start + k, 1);
            CHECK(out->count + 1 < sizeof(out->letters) && m.origin.start < length);
            const bool line = letter == ' ' && source[m.origin.start] == '\n';
            out->letters[out->count] = line ? '~' : (char)letter;
            const litryn_typography_values *const v = c->values;
            letter_values *const to = &out->of[letter];
            *to = (letter_values){.size = v->font_size,
                                  .tracking = v->tracking,
                                  .weight = litryn_typography_weight_number(v->weight),
                                  .style = v->style,
                                  .lines = v->decoration,
                                  .script = v->position,
                                  .color = v->color};
            CHECK(v->font_family.length < sizeof(to->family));
            memcpy(to->family, litryn_evaluated_text(view, v->font_family), v->font_family.length);
            out->at[out->count++] = *to;
        }
    }
    return true;
}

/* Whether the document read from its bytes alone shows what the session shows after its changes. */
static bool shows_cold(document *d)
{
    static shown_text warm;
    static shown_text cold;
    size_t length;
    const unsigned char *const bytes = litryn_editor_session_bytes(d->session, &length);
    const size_t head = sizeof(declared) - 1;
    marked_text text = {
        .length = length - head - (sizeof(closed) - 1), .from = d->from - head, .to = d->to - head};
    CHECK(text.length < sizeof(text.bytes));
    memcpy(text.bytes, bytes + head, text.length);
    document alone;
    CHECK(document_open(&alone, &text) && text_shown(d, &warm) && text_shown(&alone, &cold) &&
          document_close(&alone));
    bool same = !strcmp(warm.letters, cold.letters);
    for (size_t i = 0; same && i < warm.count; ++i)
    {
        same = !values_apart(&warm.at[i], &cold.at[i]);
    }
    return same;
}

/* The changes of selected text --------------------------------------------------------------- */

/* One step of tests/selected_formats.txt on an open document: it writes what stands there, asked
 * again nothing, Undo and Redo give the texts before and after it, and the new one read alone
 * shows the same. */
static bool step_holds(document *d, const char *line, size_t length, const marked_text *before,
                       marked_text *after)
{
    const char *const sign = memchr(line, ':', length);
    CHECK(sign && sign[1] == ' ');
    const size_t asked = (size_t)(sign - line);
    const bool cannot = length - asked - 2 == 7 && !memcmp(sign + 2, "refused", 7);
    *after = *before;
    CHECK(cannot || marked_read(sign + 2, length - asked - 2, after));
    bool wrote;
    bool again = false;
    bool refused[2] = {false, false};
    CHECK(ask(d, line, asked, &wrote, &refused[0]));
    bool holds =
        refused[0] == cannot && holds_text(d, after, true) && (!wrote || stays_selected(d));
    const bool emptied = asked > 8 && !memcmp(line + asked - 8, " emptied", 8);
    CHECK(emptied || ask(d, line, asked, &again, &refused[1]));
    holds = holds && !again && !refused[1] && holds_text(d, after, true);
    if (!holds)
    {
        fprintf(stderr, "%.*s%s\n", (int)length, line, again ? " (asked again writes)" : "");
        text_told(d, refused[0] || refused[1] ? "refused" : "got");
        return false;
    }
    CHECK(!wrote || (step(d, LITRYN_EDITOR_UNDO) && holds_text(d, before, false) &&
                     step(d, LITRYN_EDITOR_REDO) && holds_text(d, after, false)));
    CHECK(shows_cold(d));
    return true;
}

static bool table_holds(void)
{
    litryn_vector file;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/selected_formats.txt", &file));
    const char *const bytes = (const char *)file.data;
    document d = {0};
    marked_text texts[2];
    size_t sources = 0;
    size_t steps = 0;
    size_t failed = 0;
    bool open = false; /* Whether the source's steps still hold. */
    for (size_t at = 0; at < file.length;)
    {
        const char *const end = memchr(bytes + at, '\n', file.length - at);
        CHECK(end);
        const size_t length = (size_t)(end - (bytes + at));
        const bool asked = length > 2 && !memcmp(bytes + at, "  ", 2);
        if (asked && open)
        {
            open = step_holds(&d, bytes + at + 2, length - 2, &texts[steps % 2],
                              &texts[(steps + 1) % 2]);
            failed += !open;
            ++steps;
        }
        else if (!asked && length && memcmp(bytes + at, "--", 2))
        {
            CHECK(!d.session || document_close(&d));
            CHECK(marked_read(bytes + at, length, &texts[steps % 2]));
            CHECK(document_open(&d, &texts[steps % 2]));
            open = true;
            ++sources;
        }
        at += length + 1;
    }
    CHECK(document_close(&d));
    litryn_vector_destroy(&file);
    CHECK(!failed && sources >= 90 && steps >= 190);
    printf("PASS %zu changes of selected text on %zu texts write the source expected, once, and "
           "Undo gives back the one before\n",
           steps, sources);
    return true;
}

/* Random texts ----------------------------------------------------------------------------- */

/* A text being written at random: words of letters that each stand in it once, in commands and
 * blocks inside one another. */
typedef struct writer
{
    marked_text *text;
    litryn_u64 seed;
    char letters[53];   /* The letters that stand in it, */
    unsigned letter;    /* and how many. */
    size_t places[52];  /* Where each stands, */
    unsigned code[128]; /* the values its \verb sets itself, 0 in none: its size and family, */
    size_t span[128];   /* and in which of the spans, 0 for none: the letters of the outermost \link
                         * or \nobreak in a script, or in the line where none is. */

    struct
    {
        size_t first, end;
    } spans[128];

    size_t span_count, within; /* The spans begun, and the one being written. */
    bool letterless, too_long; /* No letter was left for a word, or no room. */
} writer;

/* A number below `count`. */
static unsigned drawn(writer *w, unsigned count)
{
    w->seed = w->seed * 6364136223846793005u + 1442695040888963407u;
    return (unsigned)(w->seed >> 33) % count;
}

static void put(writer *w, const char *bytes)
{
    const size_t length = strlen(bytes);
    w->too_long = w->too_long || w->text->length + length > sizeof(w->text->bytes);
    if (!w->too_long)
    {
        memcpy(w->text->bytes + w->text->length, bytes, length);
        w->text->length += length;
    }
}

static void word_write(writer *w, unsigned code)
{
    static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (unsigned left = 1 + drawn(w, 3); left; --left)
    {
        if (w->letter == COUNT(w->places))
        {
            w->letterless = true;
            return;
        }
        const char letter[2] = {letters[w->letter], 0};
        w->code[(unsigned char)*letter] = code;
        w->span[(unsigned char)*letter] = w->within;
        w->letters[w->letter] = *letter;
        w->places[w->letter++] = w->text->length;
        put(w, letter);
    }
}

/* The inside of a line: words, commands to `depth` levels, code and pictures. No two commands
 * beside each other are the same, which would be one written twice. */
static void line_write(writer *w, unsigned depth, bool script, bool link)
{
    static const char *const heads[] = {
        "\\strong{",
        "\\emph{",
        "\\strike{",
        "\\underline{",
        "\\color(red){",
        "\\color(blue){",
        "\\format(font-size: 20pt){",
        "\\format(font-size: 18pt){",
        "\\format(font-size: 20pt, color: red){",
        "\\format(font-weight: 600){",
        "\\format(font-weight: 700){",
        "\\format(font-family: \"JetBrains Mono\"){",
        "\\format(big){",
        "\\format(heavy, color: red){",
        "\\format(term){",
        "\\nobreak{",
        "\\link(\"https://x\"){",
        "\\link(\"https://x\", color: blue){",
        "^{",
        "_{",
    };

    enum
    {
        HOLDS = COUNT(heads) - 5,
        LINKS = COUNT(heads) - 4,
        SCRIPTS = COUNT(heads) - 2
    };

    static const char *const between[] = {"\\newline ",       " ",      "\n",      " \n",
                                          "\n-- A remark.\n", "\\tab ", " \\tab  "};
    size_t last = SIZE_MAX;
    for (unsigned parts = 1 + drawn(w, 3), k = 0; k < parts; ++k)
    {
        const unsigned kind = drawn(w, 100);
        const size_t head = drawn(w, COUNT(heads));
        const size_t gap = k && drawn(w, 100) < 30 ? drawn(w, COUNT(between)) : COUNT(between);
        put(w, gap < COUNT(between) ? between[gap] : "");
        const bool script_head = head >= SCRIPTS;
        const bool link_head = head >= LINKS && !script_head;
        if (depth && kind < 55 && head != last && !(script && script_head) && !(link && link_head))
        {
            const size_t round = w->within;
            w->within = script_head ? 0 : round;
            const bool begins = head >= HOLDS && !script_head && !w->within;
            if (begins && w->span_count + 1 < COUNT(w->spans))
            {
                w->within = ++w->span_count;
                w->spans[w->within].first = w->letter;
            }
            put(w, heads[head]);
            line_write(w, depth - 1, script || script_head, link || link_head);
            put(w, "}");
            w->spans[w->within].end = w->letter;
            w->within = round;
            last = head;
            continue;
        }
        if (kind >= 55 && kind < 59 && last != COUNT(heads))
        {
            const bool styled = drawn(w, 3) == 0;
            put(w, styled ? "\\verb(style: plain){" : "\\verb{");
            word_write(w, SIZE | FAMILY | (styled ? WEIGHT : 0u));
            put(w, "}");
            last = COUNT(heads);
            continue;
        }
        last = SIZE_MAX;
        if (kind >= 59 && kind < 62)
        {
            put(w, "\\rectangle(width: 3mm, height: 2mm)");
        }
        word_write(w, 0);
    }
}

/* Paragraphs, and blocks of them to `depth` levels. */
static void text_write(writer *w, unsigned depth, bool cell)
{
    static const char *const blocks[] = {"\\block(font-weight: 700){",
                                         "\\block(underline: true){",
                                         "\\block(font-size: 18pt){",
                                         "\\block(font-size: 20pt){",
                                         "\\align(center){",
                                         "\\block(big){",
                                         "\\block(color: red, align: center){",
                                         "\\quote{",
                                         "\\quote(font-size: 18pt){"};
    static const char *const headings[] = {"\\heading{", "\\heading(font-size: 20pt){",
                                           "\\heading(color: red){", "\\heading(level: 2){"};
    size_t last = SIZE_MAX;
    for (unsigned parts = 1 + drawn(w, 3), k = 0; k < parts; ++k)
    {
        put(w, k ? "\n\n" : "");
        const unsigned kind = drawn(w, 100);
        const size_t block = drawn(w, COUNT(blocks));
        if (depth && kind < 30 && block != last)
        {
            put(w, blocks[block]);
            text_write(w, depth - 1, cell);
            put(w, "}");
            last = block;
            continue;
        }
        last = SIZE_MAX;
        if (depth && kind >= 30 && kind < 42)
        {
            put(w, drawn(w, 3) ? "\\list{" : "\\list(font-size: 20pt){");
            for (unsigned items = 1 + drawn(w, 3); items; --items)
            {
                put(w, "\\item{");
                text_write(w, depth - 1, cell);
                put(w, "}");
            }
            put(w, "}");
        }
        else if (depth && kind >= 42 && kind < 50 && !cell)
        {
            put(w, "\\table{\\row{");
            line_write(w, 1, false, false);
            put(w, " | ");
            line_write(w, 1, false, false);
            put(w, "}\\row{\\cell(fill: red){");
            text_write(w, 0, true);
            put(w, "} | \\cell{");
            text_write(w, 0, true);
            put(w, "}}}");
        }
        else if (kind >= 50 && kind < 62)
        {
            put(w, headings[drawn(w, COUNT(headings))]);
            line_write(w, 1, false, false);
            put(w, "}");
        }
        else if (kind >= 62 && kind < 64)
        {
            put(w, "\\blankline");
        }
        else
        {
            line_write(w, drawn(w, 3), false, false);
        }
    }
}

/* What random texts are asked, the text that shows it, and the values it changes. A text is NULL
 * where the words show what stands round them, and where any value but the one asked for before it
 * is what is asked: a weight of 600 is no Strong, a subscript no superscript. */
static const struct random_change
{
    const char *asked, *form;
    unsigned values;
} random_changes[] = {
    {"font-size 20pt", "\\format(font-size: 20pt){a}", SIZE},
    {"font-size 18pt", "\\format(font-size: 18pt){a}", SIZE},
    {"font-size 12pt", "a", SIZE},
    {"color red", "\\color(red){a}", COLOR},
    {"color blue", "\\color(blue){a}", COLOR},
    {"font-weight 600", "\\format(font-weight: 600){a}", WEIGHT},
    {"font-weight 400", "a", WEIGHT},
    {"strong on", "\\strong{a}", WEIGHT},
    {"strong off", NULL, WEIGHT},
    {"emphasis on", "\\emph{a}", STYLE},
    {"emphasis off", "a", STYLE},
    {"strike on", "\\strike{a}", STRIKE},
    {"strike off", "a", STRIKE},
    {"underline on", "\\underline{a}", UNDERLINE},
    {"underline off", "a", UNDERLINE},
    {"superscript on", "^{a}", SCRIPT},
    {"superscript off", NULL, SCRIPT},
    {"subscript on", "_{a}", SCRIPT},
    {"font-family JetBrains Mono", "\\format(font-family: \"JetBrains Mono\"){a}", FAMILY},
    {"font-family EB Garamond", "\\format(font-family: \"EB Garamond\"){a}", FAMILY},
    {"font-size emptied", NULL, SIZE},
    {"color emptied", NULL, COLOR},
    {"font-weight emptied", NULL, WEIGHT},
    {"style big", NULL, ~0u},
};

static letter_values random_values[COUNT(random_changes)];

static bool random_values_read(void)
{
    static shown_text shown;
    for (size_t k = 0; k < COUNT(random_changes); ++k)
    {
        marked_text text = {.from = 0};
        const char *const form = random_changes[k].form ? random_changes[k].form : "a";
        text.length = text.to = strlen(form);
        memcpy(text.bytes, form, text.length);
        text.from =
            (size_t)(strchr(form[text.length - 1] == '}' ? strrchr(form, '{') : form, 'a') - form);
        text.to = text.from + 1;
        document d;
        CHECK(document_open(&d, &text) && text_shown(&d, &shown) && document_close(&d));
        random_values[k] = shown.of['a'];
    }
    return true;
}

/* Whether the words [first, last] are pieces of code that set these values themselves: a size, a
 * family or such a one's weight is then asked of each, and the blanks between them show none. */
static bool code_alone(const writer *w, size_t first, size_t last, unsigned values)
{
    size_t i = first;
    while (i <= last && (w->code[(unsigned char)w->text->bytes[w->places[i]]] & values))
    {
        ++i;
    }
    return i > last;
}

/* Whether letter `k`, one of the words [first, last], may show something else than a change asks:
 * code keeps its look beside words that show it, and a script round a link or a \nobreak goes on
 * where the words are a part of that. */
static bool stays(const writer *w, size_t k, size_t first, size_t last, unsigned values)
{
    const unsigned char letter = (unsigned char)w->text->bytes[w->places[k]];
    const size_t span = w->span[letter];
    if (values == SCRIPT && span)
    {
        return w->spans[span].first < first || w->spans[span].end > last + 1;
    }
    return (w->code[letter] & values) && !code_alone(w, first, last, values);
}

/* Whether the space, tab or line break at place `at` of a shown text does what it must in a change
 * of the words between the places `first` and `last`: among them it shows what they are asked, and
 * outside what it did. One that is a line ending beside the words may go with the text on either
 * side of it, and a line break shows nothing. */
static bool space_shows(const writer *w, const size_t words[2], const struct random_change *c,
                        const letter_values *asked, const shown_text *before,
                        const shown_text *after, size_t at)
{
    size_t left = at;
    size_t right = at;
    bool line = false;
    while (left && !isalpha((unsigned char)before->letters[left]))
    {
        line = line || !strchr(" \t", before->letters[left]);
        --left;
    }
    while (right + 1 < before->count && !isalpha((unsigned char)before->letters[right]))
    {
        line = line || !strchr(" \t", before->letters[right]);
        ++right;
    }
    const unsigned changed = values_apart(&before->at[at], &after->at[at]);
    const char *const beside[2] = {strchr(w->letters, before->letters[left]),
                                   strchr(w->letters, before->letters[right])};
    if (!beside[0] || !beside[1])
    {
        return true;
    }
    const size_t k[2] = {(size_t)(beside[0] - w->letters), (size_t)(beside[1] - w->letters)};
    const bool among = k[0] >= words[0] && k[1] <= words[1];
    if (before->letters[at] == '\n')
    {
        return true;
    }
    if (!among)
    {
        return !changed || (line && (k[0] == words[1] || k[1] == words[0]));
    }
    const bool told = asked && !stays(w, k[0], words[0], words[1], c->values) &&
                      !stays(w, k[1], words[0], words[1], c->values) &&
                      !code_alone(w, words[0], words[1], c->values);
    return !(changed & ~c->values) && !(told && (values_apart(asked, &after->at[at]) & c->values));
}

/* Whether a change of the words [first, last] of `w` did what was asked, unless they cannot take
 * it, and no more: every other letter shows what it did, and all else of the words. */
static bool change_shows(const writer *w, size_t first, size_t last, size_t change, bool refused,
                         const shown_text *before, const shown_text *after)
{
    const struct random_change *const c = &random_changes[change];
    if (strcmp(before->letters, after->letters))
    {
        fprintf(stderr, "  text %s\n  then %s\n", before->letters, after->letters);
        return false;
    }
    for (size_t k = 0; k < w->letter; ++k)
    {
        const unsigned char letter = (unsigned char)w->text->bytes[w->places[k]];
        const bool words = k >= first && k <= last;
        const unsigned changed = values_apart(&before->of[letter], &after->of[letter]);
        unsigned wrong = changed & ~(words ? c->values : 0u);
        const bool told = words && !stays(w, k, first, last, c->values);
        if (told && c->form)
        {
            wrong |= values_apart(&random_values[change], &after->of[letter]) & c->values;
        }
        const bool off = told && !refused && !c->form && strstr(c->asked, " off");
        wrong |= off && !(values_apart(&random_values[change - 1], &after->of[letter]) & c->values)
                     ? c->values
                     : 0u;
        if (wrong)
        {
            fprintf(stderr, "  %c, %s, shows other values %x\n", letter,
                    words ? "selected" : "beside", wrong);
            return false;
        }
    }
    const size_t words[2] = {first, last};
    for (size_t at = 0; at < before->count; ++at)
    {
        if (!isalpha((unsigned char)before->letters[at]) &&
            !space_shows(w, words, c, c->form && !refused ? &random_values[change] : NULL, before,
                         after, at))
        {
            fprintf(stderr, "  space %zu of '%s' shows other values\n", at, before->letters);
            return false;
        }
    }
    return true;
}

typedef struct random_counts
{
    size_t texts, changes, refused, unselected;
} random_counts;

/* Three changes at random of random words of the text, then each undone. */
static bool random_changes_hold(document *d, writer *w, size_t first, size_t last,
                                random_counts *counts)
{
    static shown_text shown[2];
    size_t steps = 0;
    CHECK(text_shown(d, &shown[0]));
    for (size_t k = 0; k < 3; ++k)
    {
        const size_t change = drawn(w, COUNT(random_changes));
        const char *const asked = random_changes[change].asked;
        const document was = *d;
        bool wrote;
        bool again = false;
        bool refused;
        bool refused_again;
        CHECK(ask(d, asked, strlen(asked), &wrote, &refused));
        const bool stays = !wrote || stays_selected(d);
        CHECK(text_shown(d, &shown[1]));
        /* A value given by a command that holds other words too, and cannot be parted, stays: of
         * all the words, or of those the change did not reach when it is asked again. */
        const bool may_stay = strstr(asked, " emptied") || !strcmp(asked, "superscript off");
        bool holds = stays && (!refused || may_stay);
        holds = holds && change_shows(w, first, last, change, refused, &shown[0], &shown[1]);
        /* Every few, what the text shows read alone. */
        holds = holds && (!wrote || counts->changes % 8 || shows_cold(d));
        if (holds && !strstr(asked, "emptied"))
        {
            CHECK(ask(d, asked, strlen(asked), &again, &refused_again));
            holds = !again && (refused_again == refused || may_stay);
        }
        if (!holds)
        {
            fprintf(stderr, "%s%s%s%s\n", asked, refused ? " refused" : "",
                    stays ? "" : " leaves other words selected, or none",
                    again ? " asked again writes" : "");
            text_told(d, "now");
            CHECK(!wrote || step(d, LITRYN_EDITOR_UNDO));
            d->from = was.from;
            d->to = was.to;
            text_told(d, "was");
            return false;
        }
        shown[0] = shown[1];
        steps += wrote;
        ++counts->changes;
        counts->refused += refused;
    }
    for (; steps; --steps)
    {
        CHECK(step(d, LITRYN_EDITOR_UNDO));
    }
    CHECK(holds_text(d, w->text, false));
    return true;
}

/* A value no command of the text gives, set on its words, set again and taken away: the text is
 * the first one. */
static bool round_trip_holds(document *d, const marked_text *text)
{
    static const char *const asked[] = {"tracking 0.05em", "tracking 0.1em", "tracking emptied"};
    d->from = sizeof(declared) - 1 + text->from;
    d->to = sizeof(declared) - 1 + text->to;
    for (size_t k = 0; k < COUNT(asked); ++k)
    {
        bool wrote;
        bool refused;
        CHECK(ask(d, asked[k], strlen(asked[k]), &wrote, &refused));
        CHECK(wrote && !refused);
    }
    if (!holds_text(d, text, true))
    {
        text_told(d, "round trip");
        return false;
    }
    return true;
}

/* The random texts of `count` seeds from `seed` on. */
static bool random_texts(litryn_u64 seed, size_t count)
{
    random_counts counts = {0};
    size_t failed = 0;
    CHECK(random_values_read());
    for (size_t k = 0; k < count; ++k)
    {
        static marked_text text;
        text = (marked_text){0};
        writer w = {.text = &text, .seed = seed + k};
        text_write(&w, 2, false);
        if (!w.letter || w.letterless || w.too_long)
        {
            continue;
        }
        const size_t first = drawn(&w, w.letter);
        const size_t last = first + drawn(&w, w.letter - (unsigned)first);
        text.from = w.places[first];
        text.to = w.places[last] + 1;
        document d;
        CHECK(document_open(&d, &text) && ready(d.session));
        ++counts.texts;
        litryn_live_edit_target target;
        if (!selected(&d, &target))
        {
            ++counts.unselected;
        }
        else if (!random_changes_hold(&d, &w, first, last, &counts) || !round_trip_holds(&d, &text))
        {
            fprintf(stderr, "of seed %llu: %.*s\n", (unsigned long long)(seed + k),
                    (int)text.length, text.bytes);
            ++failed;
        }
        CHECK(document_close(&d));
    }
    CHECK(!failed);
    printf("PASS %zu random changes of %zu random texts (%zu refused, %zu texts without a "
           "selection): the words show what is asked, all else what it did\n",
           counts.changes, counts.texts, counts.refused, counts.unselected);
    return true;
}

static bool random_case(litryn_u64 seed)
{
    return random_texts(seed, test_size_reduced() ? 50 : 400);
}

/* Text typed at a caret --------------------------------------------------------------------- */

/* What is chosen at a caret, asked as a change of selected text is. */
typedef struct chosen_format
{
    char value[64];
    litryn_editor_typing_format format;
} chosen_format;

static void format_chosen(const char *asked, chosen_format *out)
{
    const litryn_editor_command c = asked_command(asked, strlen(asked));
    litryn_editor_typing_format *const f = &out->format;
    *f = (litryn_editor_typing_format){.kind = LITRYN_EDITOR_TYPING_MARK,
                                       .wrapper = c.wrapper,
                                       .on = c.wrapper_state == LITRYN_AUTHORED_EDIT_WRAPPER_ON};
    if (c.kind == LITRYN_EDITOR_TEXT_STYLE)
    {
        snprintf(out->value, sizeof(out->value), "%s", c.style);
        *f = (litryn_editor_typing_format){
            .kind = LITRYN_EDITOR_TYPING_STYLE, .text = out->value, .length = strlen(out->value)};
    }
    else if (c.kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        *f = (litryn_editor_typing_format){.kind = LITRYN_EDITOR_TYPING_PROPERTY,
                                           .property = c.property};
        snprintf(out->value, sizeof(out->value), "%.*s", (int)c.property.length,
                 c.property.length ? (const char *)c.property.text : "");
        f->property.text = c.property.length ? (const unsigned char *)out->value : NULL;
    }
}

/* What is typed at a caret; or pasted there, with the source a copy carries beside its text. */
typedef struct typed_text
{
    const char *text, *source;
} typed_text;

/* Types `t` at the caret the document's words are, with the formats chosen there; the words are
 * then what was typed, and *wrote says whether anything was. */
static bool typed_at(document *d, typed_text t, const litryn_editor_typing_format *formats,
                     size_t count, bool *wrote)
{
    const char *const text = t.text;
    const char *const last = text + strlen(text) - 1;
    litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .typing = t.source ? 0 : 5,
                               .source = t.source,
                               .source_length = t.source ? strlen(t.source) : 0,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .formats = formats,
                               .format_count = count,
                               .text = text,
                               .length = strlen(text)};
    litryn_editor_receipt receipt;
    CHECK(selected(d, &c.target) && execute(d, c, &receipt));
    *wrote = receipt.status == LITRYN_OK && receipt.update.committed;
    if (*wrote)
    {
        size_t length;
        const char *const bytes = (const char *)litryn_editor_session_bytes(d->session, &length);
        const char *const from = memchr(bytes, *text, length);
        const char *const to = memchr(bytes, *last, length);
        CHECK(from && to);
        d->from = (size_t)(from - bytes);
        d->to = (size_t)(to + 1 - bytes);
    }
    return true;
}

/* What the toolbar reads of the document's words, or of text typed at their caret with the formats
 * chosen there: `given` and `effective` of the fields' JSON, no place told, and the marks; and in
 * `idle` which of those formats it says change nothing, a set of `1u << k`. */
static bool caret_reading(document *d, const litryn_editor_typing_format *formats, size_t count,
                          char *out, size_t size, unsigned *idle)
{
    litryn_editor_command c = {.formats = formats, .format_count = count};
    litryn_vector json;
    CHECK(selected(d, &c.target));
    CHECK(litryn_editor_session_paragraph_fields(d->session, &c, 16384, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *const text = strstr(json.data, "\"text\":");
    size_t length = 0;
    CHECK(text && strlen(text) < size);
    const char *p = strstr(text, "\"given\":");
    const char *const end = p ? strstr(p, ",\"caret\"") : NULL;
    const char *const until = end ? end : p ? strstr(p, "}}") + 1 : text + strlen(text);
    for (p = p ? p : text; p < until; ++p)
    {
        /* A value's place, behind the string it is the place of. */
        if (*p == ',' && p[-1] == '"' && isdigit((unsigned char)p[1]))
        {
            length += (size_t)snprintf(out + length, size - length, ",null");
            p += strspn(p + 1, "0123456789");
            continue;
        }
        out[length++] = *p;
    }
    out[length] = 0;
    unsigned marks = end ? (unsigned)strtoul(strstr(end, "\"marks\":") + 8, NULL, 10) : 0;
    *idle = 0;
    for (const char *k = end ? strstr(end, "\"idle\":[") + 7 : NULL; k && *k != ']';)
    {
        char *past;
        const unsigned long of = strtoul(k + 1, &past, 10);
        CHECK(past == k + 1 || of < count);
        *idle |= past == k + 1 ? 0 : 1u << of;
        k = past;
    }
    for (unsigned k = 0;
         c.target.anchor != c.target.focus && k <= LITRYN_AUTHORED_WRAPPER_UNDERLINE; ++k)
    {
        const litryn_editor_command q = {.revision =
                                             litryn_editor_session_state(d->session).revision,
                                         .kind = LITRYN_EDITOR_SET_FORMAT,
                                         .target = c.target,
                                         .format_visual = true,
                                         .wrapper = (litryn_authored_wrapper_kind)k,
                                         .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_format_query(d->session, &q, &receipt) == LITRYN_OK);
        marks |= receipt.format.state == LITRYN_LIVE_FORMAT_ON ? 1u << k : 0;
    }
    snprintf(out + length, size - length, " marks %x", marks);
    litryn_vector_destroy(&json);
    return true;
}

static bool text_reading(document *d, const litryn_editor_typing_format *formats, size_t count,
                         char *out, size_t size)
{
    unsigned idle;
    return caret_reading(d, formats, count, out, size, &idle);
}

typedef struct typed_counts
{
    size_t texts, formatted, untyped;
} typed_counts;

/* Text typed at `text`'s caret with formats chosen there, against the same typed plainly and then
 * selected and changed: one source, in one Undo step, and typing goes on in it. */
static bool typed_as_selected(const marked_text *text, typed_text typed, const char *const *asked,
                              size_t count, typed_counts *counts)
{
    document plain;
    document d;
    chosen_format chosen[4];
    litryn_editor_typing_format formats[4];
    bool wrote[2];
    CHECK(document_open(&plain, text) && document_open(&d, text) && ready(d.session));
    litryn_live_edit_target at;
    if (!selected(&d, &at))
    {
        return document_close(&plain) && document_close(&d);
    }
    for (size_t k = 0; k < count; ++k)
    {
        format_chosen(asked[k], &chosen[k]);
        formats[k] = chosen[k].format;
    }
    static char read[2][8192], alone[2][8192];
    unsigned idle;
    unsigned nothing = 0; /* The changes that do nothing of the typed words. */
    ++counts->texts;
    CHECK(text_reading(&d, NULL, 0, alone[0], sizeof(alone[0])) &&
          caret_reading(&d, formats, count, read[0], sizeof(read[0]), &idle) &&
          typed_at(&plain, typed, NULL, 0, &wrote[0]) &&
          typed_at(&d, typed, formats, count, &wrote[1]));
    CHECK(!wrote[0] || text_reading(&plain, NULL, 0, alone[1], sizeof(alone[1])));
    bool holds = wrote[0] == wrote[1];
    counts->untyped += !wrote[0];
    bool changed = false;
    bool refused = false;
    for (size_t k = 0; holds && wrote[0] && k < count; ++k)
    {
        bool one;
        bool cannot;
        CHECK(ask(&plain, asked[k], strlen(asked[k]), &one, &cannot));
        changed = changed || one;
        refused = refused || cannot;
        nothing |= one ? 0 : 1u << k;
    }
    size_t length[2];
    const unsigned char *const bytes[2] = {litryn_editor_session_bytes(plain.session, &length[0]),
                                           litryn_editor_session_bytes(d.session, &length[1])};
    holds = holds && length[0] == length[1] && !memcmp(bytes[0], bytes[1], length[0]);
    counts->formatted += changed;
    /* The caret's reading before is the typed words' after, or says that they take not all; with
     * nothing chosen it is what they are typed plainly. What is pasted has formats of its own. */
    CHECK(!wrote[0] || text_reading(&plain, NULL, 0, read[1], sizeof(read[1])));
    const bool told = strstr(read[0], "\"refused\"") != NULL;
    if (holds && wrote[0] && !typed.source &&
        (told != refused || (!told && (idle != nothing || strcmp(read[0], read[1]) != 0)) ||
         strcmp(alone[0], alone[1]) != 0))
    {
        fprintf(stderr,
                "  caret reads %s, idle %x\n  words read  %s, idle %x\n"
                "  with nothing chosen %s\n  the words          %s\n",
                read[0], idle, read[1], nothing, alone[0], alone[1]);
        holds = false;
    }
    if (holds && wrote[1])
    {
        static shown_text shown;
        const unsigned char last = (unsigned char)typed.text[strlen(typed.text) - 1];
        litryn_editor_receipt receipt;
        litryn_editor_command next = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                      .typing = typed.source ? 6 : 5,
                                      .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                      .text = "*",
                                      .length = 1};
        CHECK(ready(d.session) && settled_caret(d.session, &next.target) &&
              execute(&d, next, &receipt) && receipt.status == LITRYN_OK);
        CHECK(text_shown(&d, &shown));
        const unsigned apart = values_apart(&shown.of['*'], &shown.of[last]);
        /* The first letters are a step of their own where several edits write them. */
        CHECK(step(&d, LITRYN_EDITOR_UNDO));
        const bool undone = holds_text(&d, text, false) ||
                            (step(&d, LITRYN_EDITOR_UNDO) && holds_text(&d, text, false));
        if (apart || !undone)
        {
            fprintf(stderr, "%s\n", apart ? "the next letter shows other values" : "Undo leaves");
            holds = false;
        }
    }
    if (!holds)
    {
        plain.from = plain.to = d.from = d.to = SIZE_MAX;
        text_told(&plain, "selected");
        text_told(&d, "typed   ");
        fprintf(stderr, "  \"%s\"%s%s with", typed.text, typed.source ? " of " : "",
                typed.source ? typed.source : "");
        for (size_t k = 0; k < count; ++k)
        {
            fprintf(stderr, " %s,", asked[k]);
        }
        fprintf(stderr, " at %zu of %.*s\n", text->from, (int)text->length, text->bytes);
    }
    CHECK(document_close(&plain) && document_close(&d));
    return holds;
}

static bool typed_texts(litryn_u64 seed, size_t count)
{
    static const typed_text typed[] = {{"?", NULL},
                                       {"?", NULL},
                                       {"?!", NULL},
                                       {"? !", NULL},
                                       {"?  {!", NULL},
                                       {"?\n!", NULL},
                                       {"?x!", "?\\strong{x}!"},
                                       {"?x!", "\\format(font-size: 20pt){?x}\\emph{!}"},
                                       {"?\n!", "?\n\n!"}};
    typed_counts counts = {0};
    size_t failed = 0;
    for (size_t k = 0; k < count; ++k)
    {
        static marked_text text;
        text = (marked_text){0};
        writer w = {.text = &text, .seed = seed + k};
        text_write(&w, 2, false);
        if (!w.letter || w.letterless || w.too_long)
        {
            continue;
        }
        text.from = w.places[drawn(&w, w.letter)];
        text.from += drawn(&w, 2);
        text.to = text.from;
        const char *asked[3];
        const size_t changes = 1 + drawn(&w, COUNT(asked));
        for (size_t c = 0; c < changes; ++c)
        {
            asked[c] = random_changes[drawn(&w, COUNT(random_changes))].asked;
        }
        if (!typed_as_selected(&text, typed[drawn(&w, COUNT(typed))], asked, changes, &counts))
        {
            fprintf(stderr, "of seed %llu\n", (unsigned long long)(seed + k));
            ++failed;
        }
    }
    CHECK(!failed);
    printf("PASS %zu texts typed at a caret with random formats chosen there (%zu changed by "
           "them, %zu carets that take none) are what they are typed plainly and changed\n",
           counts.texts, counts.formatted, counts.untyped);
    return true;
}

static bool typed_case(litryn_u64 seed)
{
    return typed_texts(seed, test_size_reduced() ? 50 : 300);
}

/* What the fields say ---------------------------------------------------------------------- */

/* What stands between `from` and `until` of the fields' JSON without its quotes, a value's place
 * in the source as `@` when the value stands there. */
static bool json_piece(const document *d, const litryn_vector *json, const char *from,
                       const char *until, char *out, size_t size)
{
    const char *const text = json->data;
    const char *const at = strstr(text, from);
    const char *const end = at ? strstr(at + strlen(from), until) : NULL;
    CHECK(end);
    size_t length = 0;
    size_t source_length;
    const char *const source =
        (const char *)litryn_editor_session_bytes(d->session, &source_length);
    out[0] = 0;
    const char *value = NULL; /* The string read last. */
    size_t value_length = 0;
    for (const char *p = at + strlen(from); p < end; ++p)
    {
        CHECK(length + 24 < size);
        if (*p == '"')
        {
            const char *const close = strchr(p + 1, '"');
            CHECK(close);
            value = p + 1;
            value_length = (size_t)(close - value);
            length +=
                (size_t)snprintf(out + length, size - length, "%.*s", (int)value_length, value);
            p = close;
        }
        else if (isdigit((unsigned char)*p))
        {
            char *past;
            const size_t place = strtoul(p, &past, 10);
            const bool there = value && place + value_length <= source_length &&
                               !memcmp(source + place, value, value_length);
            length += (size_t)snprintf(out + length, size - length, there ? "@" : "%zu", place);
            p = past - 1;
        }
        else
        {
            out[length++] = *p;
        }
        out[length] = 0;
    }
    return true;
}

/* The selected words' values as the toolbar and Properties show them: which ones the words differ
 * in, what gives those that do not come from their paragraph, and the size, weight and family they
 * have alike; and over several paragraphs the spaces and indents that differ. */
static bool values_read(void)
{
    static const struct
    {
        const char *text;
        const char *mixed, *given, *size, *weight;
        const char *differ; /* What the paragraphs resolve to otherwise. */
    } rows[] = {
        {"One ‹two› three", "", "", "12pt", "400", ""},
        {"One \\format(font-size: 20pt){‹two›} three", "", "[font-size,20pt,@,true]", "20pt", "400",
         ""},
        {"One \\format(font-size: 20pt, color: red){t‹w›o} three", "",
         "[font-size,20pt,@,true],[color,red,@,true]", "20pt", "400", ""},
        {"‹One \\format(font-size: 20pt){two›} three", "font-size", "", NULL, "400", ""},
        {"\\block(font-size: 20pt){One ‹two›}", "", "", "20pt", "400", ""},
        {"\\block(font-size: 20pt){One \\color(red){‹two›}}", "", "[color,red,@,true]", "20pt",
         "400", ""},
        {"\\heading{One ‹two›}", "", "", "18pt", "700", ""},
        {"\\heading{One \\strong{‹two›}}", "", "[font-weight,700,null,true]", "18pt", "700", ""},
        {"One \\emph{two \\emph{‹three›}}", "", "[italic,false,null,true]", "12pt", "400", ""},
        {"One \\underline{\\strike{‹two›}}", "",
         "[underline,true,null,true],[strike,true,null,true]", "12pt", "400", ""},
        /* A style's value stands in the style, a built-in look's nowhere. */
        {"One \\format(big){‹two›} three", "", "[font-size,20pt,@,false]", "20pt", "400", ""},
        {"One \\format(big, color: red){‹two›}", "", "[font-size,20pt,@,false],[color,red,@,true]",
         "20pt", "400", ""},
        {"One \\verb{‹two›} three", "",
         "[font-family,null,null,false],[font-size,null,null,false],[features,null,null,false]",
         "10.2pt", "400", ""},
        {"One \\verb{‹two} \\verb{three›} four", "",
         "[font-family,null,null,false],[font-size,null,null,false],[features,null,null,false]",
         "10.2pt", "400", ""},
        {"\\verb(font-size: 20pt){‹one}¶\\verb(font-size: 20pt){two} \\verb(font-size: 20pt){six›}",
         "", "[font-family,null,null,false],[font-size,20pt,null,true],[features,null,null,false]",
         "20pt", "400", ""},
        {"One \\verb{‹two} \\verb{three} four›", "font-family,font-size,features", "", NULL, "400",
         ""},
        {"\\format(font-size: 20pt){‹One} \\format(font-size: 20pt){two›}", "font-size", "", NULL,
         "400", ""},
        {"One \\verb(font-size: 9pt){‹two›} three", "",
         "[font-family,null,null,false],[font-size,9pt,@,true],[features,null,null,false]", "9pt",
         "400", ""},
        {"One \\link(\"https://x\", color: red){‹two›}", "", "[color,red,@,true]", "12pt", "400",
         ""},
        {"One \\format(font-size: 1.5em){‹two›}", "", "[font-size,1.5em,@,true]", "18pt", "400",
         ""},
        {"One \\format(font-size: 11pt + 1pt){‹two›}", "", "[font-size,11pt + 1pt,@,true]", "12pt",
         "400", ""},
        /* An object among the words and a line's end say nothing of the text. */
        {"One ‹two\\rectangle(width: 3mm, height: 2mm)\\newline{}three›", "", "", "12pt", "400",
         ""},
        /* Several paragraphs. */
        {"‹One¶Two›", "", "", "12pt", "400", ""},
        {"\\block(font-size: 20pt){‹One¶Two›}", "", "[font-size,20pt,@,true]", "20pt", "400", ""},
        {"\\format(font-size: 20pt){‹One}¶\\format(font-size: 20pt){Two›}", "",
         "[font-size,20pt,null,true]", "20pt", "400", ""},
        {"\\strong{‹One}¶\\format(font-weight: 700){Two›}", "", "[font-weight,700,null,true]",
         "12pt", "700", ""},
        {"\\heading{‹Title}¶One›", "font-size,font-weight", "", NULL, NULL,
         "font-weight,font-size,space-before"},
        {"\\heading{‹Title}¶›One", "", "", "18pt", "700", ""},
        /* A note's text is none of the words round it. */
        {"‹One\\endnote{\\format(font-size: 20pt){Note}}¶\\endnotes¶Two›", "", "", "12pt", "400",
         ""},
        {"\\block(space-after: 3pt){‹One}¶\\block(start-indent: 9pt){Two›}", "", "", "12pt", "400",
         "space-after,start-indent"},
    };

    size_t failed = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        static marked_text text;
        document d;
        litryn_live_edit_target target;
        litryn_vector json;
        char mixed[256];
        char given[512];
        char differ[256];
        CHECK(marked_read(rows[i].text, strlen(rows[i].text), &text) && document_open(&d, &text) &&
              ends_selected(&d, &target));
        CHECK(paragraph_fields(d.session, target, 8192, &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK);
        CHECK(json_piece(&d, &json, "\"text\":{\"mixed\":[", "],\"given\":", mixed, sizeof(mixed)));
        CHECK(json_piece(&d, &json, "],\"given\":[", "],\"effective\":", given, sizeof(given)));
        CHECK(json_piece(&d, &json, "\"differ\":[", "],\"text\":", differ, sizeof(differ)));
        const char *const words = strstr(json.data, "],\"effective\":");
        char size[64];
        char weight[64];
        snprintf(size, sizeof(size), "\"font-size\":\"%s\"", rows[i].size ? rows[i].size : "");
        snprintf(weight, sizeof(weight), "\"font-weight\":\"%s\"",
                 rows[i].weight ? rows[i].weight : "");
        const bool holds =
            !strcmp(mixed, rows[i].mixed) && !strcmp(given, rows[i].given) &&
            !strcmp(differ, rows[i].differ) &&
            !strstr(words, rows[i].size ? size : "\"font-size\"") == !rows[i].size &&
            !strstr(words, rows[i].weight ? weight : "\"font-weight\"") == !rows[i].weight;
        if (!holds)
        {
            fprintf(stderr, "%s\n  mixed %s\n  given %s\n  differ %s\n  %s\n", rows[i].text, mixed,
                    given, differ, words);
            ++failed;
        }
        litryn_vector_destroy(&json);
        CHECK(document_close(&d));
    }
    CHECK(!failed);
    printf("PASS the values of %zu selections as their fields read them\n", COUNT(rows));
    return true;
}

/* A space nothing writes reads as layout gives it. */
static bool spaces_read(void)
{
    static const struct
    {
        const char *text, *before, *after;
    } rows[] = {
        {"‹One›¶Two", "0pt", "6pt"},
        {"\\block(space-after: 3pt){‹One›}¶Two", "0pt", "3pt"},
        {"\\block(space-after: 0pt){‹One›}¶Two", "0pt", "0pt"},
        {"\\heading{‹One›}¶Two", "12pt", "6pt"},
        {"\\heading(space-before: 20pt){‹One›}¶Two", "20pt", "6pt"},
        {"\\title{‹One›}¶Two", "0pt", "24pt"},
        {"\\title{‹One›}¶\\author{Two}¶Three", "0pt", "12pt"},
        {"\\title{One}¶\\author{‹Two›}¶\\author{Three}¶Four", "0pt", "4pt"},
        {"\\title{One}¶\\author{‹Two›}¶Three", "0pt", "24pt"},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        static marked_text text;
        document d;
        litryn_live_edit_target target;
        CHECK(marked_read(rows[i].text, strlen(rows[i].text), &text) && document_open(&d, &text) &&
              selected(&d, &target));
        litryn_vector json;
        CHECK(paragraph_fields(d.session, target, 8192, &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK);
        char expected[96];
        snprintf(expected, sizeof(expected), "\"space-before\":\"%s\",\"space-after\":\"%s\"",
                 rows[i].before, rows[i].after);
        if (!strstr(json.data, expected))
        {
            fprintf(stderr, "%s: not %s in %s\n", rows[i].text, expected, (char *)json.data);
            return false;
        }
        litryn_vector_destroy(&json);
        CHECK(document_close(&d));
    }
    return true;
}

/* What the selected paragraph's start (0) or end (1) indent resolves to, where its lines stand. */
static bool indent_placed(document *d, size_t end, litryn_quantity_length *out)
{
    litryn_live_edit_target target;
    native_selection proof;
    CHECK(selected(d, &target));
    CHECK(litryn_live_selection_get(d->session->live, target, &proof) == LITRYN_OK);
    const litryn_publishing_paragraph *const p =
        litryn_text_paragraph_get(&proof.view.records,
                                  litryn_live_selection_paragraph(&proof, proof.first_target))
            .record->paragraph_defaults;
    *out = end ? p->end_indent : p->start_indent;
    out->absolute.denominator += !out->absolute.denominator; /* None: zero. */
    return true;
}

/* How many commands the source writes. */
static size_t commands_written(const document *d)
{
    size_t length, count = 0;
    const unsigned char *const bytes = litryn_editor_session_bytes(d->session, &length);
    for (size_t i = 0; i < length; ++i)
    {
        count += bytes[i] == '\\';
    }
    return count;
}

/* A paragraph's start and end indents read as the value to write (LANGUAGE "Indents"): written
 * where a change of them goes, on its own item or quote, on the new \\block round it where it
 * stands there with others, it leaves the paragraph where it is, and ten points more move it by
 * ten; whether the nearest scope is that own one; and how many of the scopes round it may write
 * them, the text's style one more. */
static bool indents_read(void)
{
#define IN "start-indent: 36pt, end-indent: 27pt"

    static const struct
    {
        const char *text;
        unsigned start, end, scopes;
    } rows[] = {
        {"‹X›", 0, 0, 1},
        {"\\block(" IN "){‹X›}", 36, 27, 2},
        {"\\block(" IN "){‹X›¶More.}", 36, 27, 2},
        {"\\block(" IN "){Text.¶\\heading{‹X›}}", 36, 27, 3},
        {"\\block(" IN "){Text.¶\\list{\\item{‹X›}}}", 18, 0, 1},
        {"\\block(" IN "){\\list{\\item{‹X›\\list{\\item{Two}}}\\item{Three}}}", 0, 0, 0},
        {"\\block(" IN "){\\list{\\item{One\\list{\\item{‹X›}}}}}", 18, 0, 1},
        {"\\block(" IN "){\\list(start-indent: 9pt){\\item{‹X›}}}", 9, 0, 1},
        {"\\block(" IN "){\\list{\\item(start-indent: 9pt, end-indent: 6pt){‹X›}}}", 9, 6, 1},
        {"\\block(" IN "){\\quote{‹X›}}", 18, 18, 1},
        {"\\block(" IN "){\\quote{‹X›¶More.}}", 0, 0, 0},
        {"\\list{\\item{\\block(" IN "){‹X›}}}", 36, 27, 1},
        {"\\quote{\\block(" IN "){\\block(leading: 15pt){‹X›¶More.}¶More.}}", 36, 27, 2},
        {"\\block(" IN "){\\table{\\row{‹X› | b}}}", 0, 0, 1},
        {"\\block(" IN "){\\table{\\row{\\cell(start-indent: 9pt){‹X›} | b}}}", 9, 0, 2},
        {"\\block(" IN "){Text\\footnote{‹X›}}", 0, 0, 0},
        {"\\block(" IN "){Text\\endnote{‹X›}¶\\endnotes}", 0, 0, 0},
        {"One}\n\\style(text, " IN ")\n\\paginate(two, text-style: text){‹X›", 36, 27, 1},
        {"One}\n\\style(text, " IN ")\n\\paginate(two, text-style: text){\\list{\\item{‹X›}}", 18,
         0, 1},
        {"One}\n\\style(text, " IN ")\n\\paginate(two, text-style: text){\\list{\\item{‹X›¶More.}}",
         0, 0, 0}};

#undef IN

    size_t failed = 0;
    for (size_t i = 0; i < COUNT(rows) * 2; ++i)
    {
        static marked_text text;
        const char *const written = rows[i / 2].text;
        const size_t end = i % 2;
        const unsigned value = end ? rows[i / 2].end : rows[i / 2].start;
        document d;
        litryn_live_edit_target target;
        litryn_vector json;
        CHECK(marked_read(written, strlen(written), &text) && document_open(&d, &text) &&
              selected(&d, &target));
        CHECK(paragraph_fields(d.session, target, 8192, &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK);
        char expected[96], scopes[32];
        snprintf(expected, sizeof(expected),
                 "\"start-indent\":\"%upt\",\"first-indent\":\"0pt\",\"end-indent\":\"%upt\"",
                 rows[i / 2].start, rows[i / 2].end);
        snprintf(scopes, sizeof(scopes), "],\"indents\":%u,", rows[i / 2].scopes);
        const bool read = strstr(json.data, expected) && strstr(json.data, scopes);
        if (!read && !end)
        {
            fprintf(stderr, "%s: not %s and %s in %s\n", written, expected, scopes,
                    (const char *)json.data);
        }
        failed += !read;
        const bool own = strstr(json.data, "{\"scopes\":[{\"own\":true,") != NULL;
        litryn_vector_destroy(&json);
        const size_t commands = commands_written(&d);
        litryn_quantity_length was;
        CHECK(indent_placed(&d, end, &was));
        for (unsigned more = 0; more <= 10; more += 10)
        {
            litryn_editor_command c = {.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                                       .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                                       .frame_fields = 2,
                                       .paragraph_field = end ? LITRYN_PUBLISHING_END_INDENT
                                                              : LITRYN_PUBLISHING_START_INDENT,
                                       .paragraph_length = points(value + more),
                                       .format_visual = true};
            litryn_editor_receipt receipt;
            litryn_quantity_length now;
            CHECK(selected(&d, &c.target) && execute(&d, c, &receipt));
            CHECK(receipt.status == LITRYN_OK && !receipt.format.reason);
            d.from = receipt.has_selection ? receipt.selection_from : d.from;
            d.to = receipt.has_selection ? receipt.selection_to : d.to;
            CHECK(indent_placed(&d, end, &now));
            /* In points: a point is one over 72. */
            const litryn_i64 moved =
                (litryn_i64)(now.absolute.numerator * 72 / now.absolute.denominator) -
                (litryn_i64)(was.absolute.numerator * 72 / was.absolute.denominator);
            if (moved != more)
            {
                fprintf(stderr, "%s: its %s indent %u + %u moves it by %lld\n", written,
                        end ? "end" : "start", value, more, (long long)moved);
                text_told(&d, "now");
                ++failed;
            }
        }
        if (own != (commands_written(&d) == commands))
        {
            fprintf(stderr, "%s: its nearest scope is%s its own\n", written, own ? "" : " not");
            text_told(&d, "now");
            ++failed;
        }
        CHECK(document_close(&d));
    }
    CHECK(!failed);
    printf("PASS the indents of %zu paragraphs read as what is written for them\n", COUNT(rows));
    return true;
}

/* What no part of the words can take is refused with its reason, and nothing is written. */
static bool refusals_told(void)
{
    static const struct
    {
        const char *text, *asked;
        litryn_authored_edit_capability reason;
    } rows[] = {
        /* The option would take its comment along. */
        {"One \\format(font-size: 14pt -- why⏎){‹two›}", "font-size emptied",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA},
        {"\\block(font-size: 14pt -- why⏎){‹One¶Two›}", "font-size emptied",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA},
        /* What gives it holds more than the words and is one link. */
        {"\\link(\"https://x\", font-size: 14pt){o‹n›e}", "font-size emptied",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT},
        {"^{\\link(\"https://x\"){o‹n›e}}", "superscript off",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        static marked_text text;
        document d;
        litryn_editor_receipt receipt;
        CHECK(marked_read(rows[i].text, strlen(rows[i].text), &text) && document_open(&d, &text));
        litryn_editor_command c = asked_command(rows[i].asked, strlen(rows[i].asked));
        c.format_visual = true;
        CHECK(selected(&d, &c.target) && execute(&d, c, &receipt));
        if (receipt.update.committed || receipt.format.reason != rows[i].reason ||
            !holds_text(&d, &text, false))
        {
            fprintf(stderr, "%s, %s: status %d reason %d\n", rows[i].text, rows[i].asked,
                    (int)receipt.status, (int)receipt.format.reason);
            return false;
        }
        CHECK(document_close(&d));
    }
    return true;
}

/* The formats asked, one or several between semicolons, as they are chosen at a caret. */
static size_t formats_chosen(const char *asked, chosen_format *chosen,
                             litryn_editor_typing_format *formats, size_t most)
{
    size_t count = 0;
    for (const char *at = asked; at; ++count)
    {
        char one[64];
        const char *const end = strchr(at, ';');
        const size_t length = end ? (size_t)(end - at) : strlen(at);
        CHECK(count < most && length < sizeof(one));
        memcpy(one, at, length);
        one[length] = 0;
        format_chosen(one, &chosen[count]);
        formats[count] = chosen[count].format;
        at = end ? end + 2 : NULL;
    }
    return count;
}

/* Where a format chosen at a caret cannot be written, the caret's reading says why, and text typed
 * there goes in without it. */
static bool caret_refusals_told(void)
{
    static const struct
    {
        const char *text, *asked;
        litryn_authored_edit_capability refused;
        unsigned problem;
        const char *typed;
    } rows[] = {
        /* A listing's text is its bytes. */
        {"\\verbatim{a‹›b}", "color red", LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE, 0,
         "\\verbatim{aZb}"},
        /* The option would take its comment along. */
        {"\\block(font-size: 14pt -- why⏎){‹›\\blankline}", "font-size emptied",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA, 0,
         "\\block(font-size: 14pt -- why\n){Z}"},
        {"\\link(\"https://x\", font-size: 14pt){a‹›b}", "font-size emptied",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT, 0,
         "\\link(\"https://x\", font-size: 14pt){aZb}"},
        {"a‹›b", "style nosuch", 0, 3170, "aZb"},
        {"a‹›b", "style nosuch; color red", 0, 3170, "a\\color(red){Z}b"},
        {"a‹›b", "color nosuch", 0, 3035, NULL},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        static marked_text text;
        document d;
        chosen_format chosen[2];
        litryn_editor_typing_format formats[2];
        char read[256], said[64];
        bool wrote;
        CHECK(marked_read(rows[i].text, strlen(rows[i].text), &text) && document_open(&d, &text));
        const size_t count = formats_chosen(rows[i].asked, chosen, formats, COUNT(formats));
        CHECK(text_reading(&d, formats, count, read, sizeof(read)));
        snprintf(said, sizeof(said), "{\"caret\":true,\"refused\":%u,\"problem\":%u}",
                 (unsigned)rows[i].refused, rows[i].problem);
        bool holds = strstr(read, said) != NULL;
        if (rows[i].typed)
        {
            static marked_text typed;
            typed = (marked_text){.length = strlen(rows[i].typed)};
            memcpy(typed.bytes, rows[i].typed, typed.length);
            CHECK(typed_at(&d, (typed_text){"Z", NULL}, formats, count, &wrote));
            holds = holds && wrote && holds_text(&d, &typed, false);
        }
        if (!holds)
        {
            fprintf(stderr, "%s, %s: reads %s\n", rows[i].text, rows[i].asked, read);
            text_told(&d, "now");
            return false;
        }
        CHECK(document_close(&d));
    }
    return true;
}

/* While Lua awaits trust the caret and the letter typed there use the same stand-ins as the page.
 * The chosen marks, fields and effective weight agree. A Lua length stands for an inch, never the
 * 20pt its command would return. */
static bool untrusted_carets_read(void)
{
    static const char head[] = "\\command(step, returns: length){ 20 * pt }\n"
                               "\\style(stepped, font-size: \\step())\n"
                               "\\paginate(text){\n";

    static const struct
    {
        const char *text, *asked, *given;
        unsigned marks;
        unsigned weight;
    } rows[] = {
        {"a‹›b", "strong on; color gray",
         "[[\"font-weight\",\"700\",null,true],[\"color\",\"gray\",null,true]]", 1, 700},
        {"a‹›b", "underline on; font-size 9",
         "[[\"font-size\",\"9pt\",null,true],[\"underline\",\"true\",null,true]]", 32, 400},
        {"\\strong{a‹›b}", "strong off", "[]", 0, 400},
        {"\\format(stepped){a‹›b}", "emphasis on",
         "[[\"font-size\",\"\\\\step()\",null,false],[\"italic\",\"true\",null,true]]", 2, 400},
        {"\\list{\\item{a^{b‹›c}}}", "subscript on", "[]", 16, 400},
        {"\\format(font-weight: 400){a‹›b}", "strong on", "[[\"font-weight\",\"700\",null,true]]",
         1, 700},
        {"a‹›b", "font-weight 700", "[[\"font-weight\",\"700\",null,true]]", 1, 700},
        {"a‹›b", "style stepped", "[[\"font-size\",\"\\\\step()\",null,false]]", 0, 400},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        static marked_text text;
        static char source[sizeof(head) + sizeof(text.bytes) + sizeof(closed)];
        document d = {0};
        litryn_live_policy policy = session_policy();
        chosen_format chosen[2];
        litryn_editor_typing_format formats[2];
        char read[1024], after[1024], said[160], marks[16], weight[32];
        CHECK(marked_read(rows[i].text, strlen(rows[i].text), &text));
        const size_t length = (size_t)snprintf(source, sizeof(source), "%s%.*s%s", head,
                                               (int)text.length, text.bytes, closed);
        d.head = sizeof(head) - 1;
        d.from = d.to = d.head + text.from;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&d.memory), 5211, &policy,
                                                      source, length, NULL, 0, NULL,
                                                      &d.session) == LITRYN_OK &&
              ready(d.session));
        const size_t count = formats_chosen(rows[i].asked, chosen, formats, COUNT(formats));
        CHECK(text_reading(&d, formats, count, read, sizeof(read)));
        snprintf(said, sizeof(said), "\"given\":%s,", rows[i].given);
        snprintf(marks, sizeof(marks), " marks %x", rows[i].marks);
        snprintf(weight, sizeof(weight), "\"font-weight\":\"%u\"", rows[i].weight);
        const char *effective = strstr(read, "\"effective\":");
        bool wrote;
        CHECK(typed_at(&d, (typed_text){.text = "Z"}, formats, count, &wrote) && wrote);
        CHECK(text_reading(&d, NULL, 0, after, sizeof(after)));
        if (!strstr(read, said) || !strstr(read, marks) || !effective ||
            !strstr(effective, weight) ||
            (strstr(rows[i].given, "step") && !strstr(effective, "\"font-size\":\"72pt\"")) ||
            strcmp(read, after))
        {
            fprintf(stderr, "%s, %s: reads %s, typed %s\n", rows[i].text, rows[i].asked, read,
                    after);
            return false;
        }
        CHECK(document_close(&d));
    }
    return true;
}

/* Text typed with what a deletion left its caret takes what it was deleted from: the caret reads
 * so, with what is chosen there changed of it. */
static bool kept_formats_read(void)
{
    static const struct
    {
        const char *text, *asked, *read, *typed;
    } rows[] = {
        {"a\\format(font-size: 20pt){b‹›}c", NULL, "\"given\":[[\"font-size\",\"20pt\",null,true]]",
         "a\\format(font-size: 20pt){Z}c"},
        {"a\\format(font-size: 20pt){b‹›}c", "color red",
         "\"given\":[[\"font-size\",\"20pt\",null,true],[\"color\",\"red\",null,true]]",
         "a\\format(font-size: 20pt, color: red){Z}c"},
        {"a\\format(font-size: 20pt){b‹›}c", "font-size emptied", "\"given\":[]", "aZc"},
        {"a\\strong{b‹›}c", "font-size 20pt",
         "\"given\":[[\"font-size\",\"20pt\",null,true],[\"font-weight\",\"700\",null,true]]",
         "a\\strong{\\format(font-size: 20pt){Z}}c"},
        {"a\\strong{b‹›}c", "strong off", "\"given\":[]", "aZc"},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        static marked_text text, typed;
        document d;
        chosen_format chosen[2];
        litryn_editor_typing_format formats[3] = {{.kind = LITRYN_EDITOR_TYPING_KEPT}};
        char read[1024];
        litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .typing = 5,
                                   .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
        litryn_editor_receipt receipt;
        bool wrote;
        CHECK(marked_read(rows[i].text, strlen(rows[i].text), &text) && document_open(&d, &text) &&
              selected(&d, &c.target) && execute(&d, c, &receipt) && receipt.formats_kept);
        d.from = d.to = sizeof(declared) - 1 + 1;
        formats[0].revision = litryn_editor_session_state(d.session).revision;
        const size_t count =
            1 + (rows[i].asked ? formats_chosen(rows[i].asked, chosen, formats + 1, 2) : 0);
        CHECK(text_reading(&d, formats, count, read, sizeof(read)) &&
              typed_at(&d, (typed_text){"Z", NULL}, formats, count, &wrote));
        typed = (marked_text){.length = strlen(rows[i].typed)};
        memcpy(typed.bytes, rows[i].typed, typed.length);
        if (!wrote || !strstr(read, rows[i].read) || !holds_text(&d, &typed, false))
        {
            fprintf(stderr, "%s, %s: reads %s\n", rows[i].text,
                    rows[i].asked ? rows[i].asked : "nothing", read);
            text_told(&d, "now");
            return false;
        }
        CHECK(document_close(&d));
    }
    return true;
}

/* A caret's reading and a letter typed with formats chosen, each allocation failing in turn:
 * nothing is changed, and nothing is left behind. */
static bool typed_allocations(void)
{
    static const char source[] =
        "\\list(font-size: 14pt){\\item{a\\format(big){b‹›c}}\\item{\\verb{d}}}";
    static const char asked[] = "color red; font-size 20pt; strong on; superscript on";
    static marked_text text;
    static char whole[8192], read[8192];
    chosen_format chosen[4];
    litryn_editor_typing_format formats[4];
    CHECK(marked_read(source, sizeof(source) - 1, &text));
    const size_t count = formats_chosen(asked, chosen, formats, COUNT(formats));
    size_t failed[2] = {0, 0};
    for (unsigned typed = 0; typed < 2; ++typed)
    {
        document d;
        litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .typing = 5,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .formats = formats,
                                   .format_count = count,
                                   .text = "Z",
                                   .length = typed};
        CHECK(document_open(&d, &text) && text_reading(&d, formats, count, whole, sizeof(whole)) &&
              selected(&d, &c.target));
        c.revision = litryn_editor_session_state(d.session).revision;
        for (bool done = false; !done; failed[typed] += !done)
        {
            litryn_vector json = {0};
            litryn_editor_receipt receipt = {0};
            const size_t live = d.memory.live_count;
            const size_t failing = d.memory.attempts + failed[typed] + 1;
            d.memory.fail_on_attempt = failing;
            c.sequence = d.sequence += typed;
            const litryn_result r =
                typed ? litryn_editor_session_execute(d.session, &c, &receipt)
                      : litryn_editor_session_paragraph_fields(d.session, &c, 16384, &json);
            const bool reached = d.memory.attempts >= failing;
            d.memory.fail_on_attempt = 0;
            done = r == LITRYN_OK && receipt.status == LITRYN_OK;
            CHECK(typed || (litryn_vector_destroy(&json), d.memory.live_count == live));
            CHECK(done || (reached && holds_text(&d, &text, false) &&
                           litryn_editor_session_state(d.session).revision == c.revision));
        }
        CHECK(typed ||
              (text_reading(&d, formats, count, read, sizeof(read)) && !strcmp(read, whole)));
        CHECK(document_close(&d));
    }
    CHECK(failed[0] > 20 && failed[1] > 20);
    printf("PASS formats chosen at a caret, read and typed with: %zu and %zu allocations failing "
           "in turn, nothing changed\n",
           failed[0], failed[1]);
    return true;
}

/* A caret where no text stands yet reads as one in text does, with and without formats chosen: what
 * is typed there shows it. */
static bool empty_carets_read(void)
{
    static const char *const texts[] = {
        "a⏎⏎‹›\\blankline⏎⏎b",
        "\\heading{‹›}",
        "\\heading(font-size: 20pt){‹›}",
        "\\block(font-size: 18pt, color: red){‹›\\blankline}",
        "\\block(big){a⏎⏎‹›\\blankline}",
        "\\list(italic: true){\\item{‹›}}",
        "\\table(header-rows: 1){\\row{\\cell{‹›}|b}}",
        "\\quote{‹›\\blankline}",
    };
    static const char *const asked[] = {"color red", "strong on", "font-size 18pt"};
    typed_counts counts = {0};
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        static marked_text text;
        document d;
        litryn_editor_command c = {0};
        litryn_vector json;
        CHECK(marked_read(texts[i], strlen(texts[i]), &text) &&
              typed_as_selected(&text, (typed_text){"?", NULL}, asked, COUNT(asked), &counts) &&
              typed_as_selected(&text, (typed_text){"?!", "?\\color(red){!}"}, asked, 1, &counts));
        CHECK(document_open(&d, &text) && selected(&d, &c.target));
        CHECK(litryn_editor_session_paragraph_fields(d.session, &c, 16384, &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK &&
              strstr(json.data, "\"caret\":true,\"empty\":true,"));
        litryn_vector_destroy(&json);
        CHECK(document_close(&d));
    }
    CHECK(!counts.untyped && counts.texts == 2 * COUNT(texts));
    return true;
}

/* A document, its selection marked, and what the reading of that says is round it: the target of
 * the link as JSON has it, NULL for no link, and whether a table is. */
typedef struct linked_text
{
    const char *line, *target;
    bool table;
} linked_text;

/* Whether the reading of `at` says `told`, a part of its JSON from a name on. */
static bool reading_says(document *d, litryn_live_edit_target at, const char *told)
{
    litryn_vector json;
    CHECK(paragraph_fields(d->session, at, 16384, &json) == LITRYN_OK &&
          litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const bool holds = strstr(json.data, told) != NULL;
    if (!holds)
    {
        char name[32];
        snprintf(name, sizeof(name), "%.*s", (int)strcspn(told, ":"), told);
        const char *const had = strstr(json.data, name);
        fprintf(stderr, "want %s\ntold %.200s\n", told, had ? had : "nothing");
    }
    litryn_vector_destroy(&json);
    return holds;
}

/* The document `line` marks, trusted, its bytes in `source`. */
static bool marked_open(document *d, const char *line, char *source, size_t size)
{
    static marked_text text;
    const litryn_live_policy policy = session_policy();
    litryn_editor_receipt receipt;
    CHECK(marked_read(line, strlen(line), &text) && text.length < size);
    memcpy(source, text.bytes, text.length);
    source[text.length] = 0;
    *d = (document){.from = text.from, .to = text.to};
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&d->memory), 5211, &policy,
                                                  source, text.length, NULL, 0, NULL,
                                                  &d->session) == LITRYN_OK &&
          execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_TRUST}, &receipt));
    return true;
}

/* The link the caret or the words stand in is the one the source writes round them: at its text's
 * first place, in it and at its last, inside a mark or round one, in a heading, an item, a cell or
 * a page's header; the words too where their selection's ends stand outside its braces. None is
 * told beside it, for words that go on past it, and for one a script puts round the text its call
 * is given, which a link round the call is round. So is a table told. */
static bool links_read(void)
{
#define PAGE(text) "-- 😀⏎\\paginate(t){\\heading(home){Home}¶" text "}⏎"
#define ADDRESS "https://a.example/\\\"q"
#define WRITTEN "\"" ADDRESS "\""
#define SITE "\\link(" WRITTEN ")"
#define SCRIPTED \
    "\\command(site, takes: inline){ return doc.link{target = 'home', body = doc.forward(body)} " \
    "}⏎"
    static const linked_text texts[] = {
        {PAGE("Åß " SITE "{th‹›is} on"), ADDRESS, false},
        {PAGE("See " SITE "{‹›this} on"), ADDRESS, false},
        {PAGE("See " SITE "{this‹›} on"), ADDRESS, false},
        {PAGE("" SITE "{‹›this} on"), ADDRESS, false},
        {PAGE("" SITE "{‹th›is} on"), ADDRESS, false},
        {PAGE("" SITE "{‹›this}"), ADDRESS, false},
        {PAGE("See " SITE "{‹this›} on"), ADDRESS, false},
        {PAGE("See " SITE "{t‹hi›s} on"), ADDRESS, false},
        {PAGE("\\strong{See " SITE "{th‹›is}} on"), ADDRESS, false},
        {PAGE("See " SITE "{t\\strong{h‹i}s› x} on"), ADDRESS, false},
        {PAGE("\\heading{" SITE "{th‹›is}}"), ADDRESS, false},
        {PAGE("\\list{\\item{" SITE "{th‹›is}}}"), ADDRESS, false},
        {PAGE("\\table{\\row{a|" SITE "{th‹›is}}}"), ADDRESS, true},
        {PAGE("\\table{\\row{\\cell{a}|\\cell{" SITE "{th‹›is}}}}"), ADDRESS, true},
        {PAGE("See \\link(home)[=[t{h‹›i\\s]=] on"), "home", false},
        {PAGE("See \\link(home, italic: true){th‹›is} on"), "home", false},
        {PAGE("See \\link(italic: true, target : home)⏎{th‹›is} on"), "home", false},
        {PAGE("See \\link( -- a (note⏎ " WRITTEN "){th‹›is} on"), ADDRESS, false},
        {"\\paginate(t, header: {See \\link(home){th‹›is}}){\\heading(home){Home}}⏎", "home",
         false},
        {PAGE("\\link(home){a " SITE "{th‹›is} b} on"), ADDRESS, false},
        {PAGE("\\link(home){a‹› " SITE "{this} b} on"), "home", false},
        {PAGE("Se‹›e \\link(home){this} on"), NULL, false},
        {PAGE("See \\link(home){this} o‹›n"), NULL, false},
        {PAGE("S‹ee \\link(home){th›is} on"), NULL, false},
        {PAGE("See \\link(home){th‹is} o›n"), NULL, false},
        {PAGE("\\table{\\row{a‹›|\\link(home){this}}}"), NULL, true},
        {PAGE("\\table{\\row{a|b}}¶\\link(home){this} o‹›n"), NULL, false},
        {SCRIPTED PAGE("See \\site{th‹›is} on"), NULL, false},
        {SCRIPTED PAGE("See \\link(home){\\site{th‹›is}} on"), "home", false},
        {PAGE("See \\link([=[https://a.example/[[1]]]=]){th‹›is} on"), "https://a.example/[[1]]",
         false},
    };
#undef SCRIPTED
#undef SITE
#undef WRITTEN
#undef ADDRESS
#undef PAGE
    size_t beside = 0;
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        static document d;
        static char source[sizeof(((marked_text *)0)->bytes) + 1];
        char told[128];
        const char *const target = texts[i].target;
        const char *const quote = target ? "\"" : "";
        snprintf(told, sizeof(told), ",\"link\":%s%s%s,\"table\":%s", quote,
                 target ? target : "null", quote,
                 texts[i].table ? "{\"header\":false,\"whole\":true,\"turn\":0}" : "null");
        litryn_live_edit_target at;
        CHECK(marked_open(&d, texts[i].line, source, sizeof(source)) && selected(&d, &at) &&
              reading_says(&d, at, told));
        /* The same words from the places just outside them: another letter's, on its far side. */
        litryn_live_snapshot now;
        litryn_native_edit_view view;
        litryn_native_edit_stop ends[4];
        CHECK(litryn_editor_session_snapshot(d.session, &now) == LITRYN_OK &&
              litryn_native_edit_get(now.interaction, &view) == LITRYN_OK);
        const size_t stops[4] = {at.anchor, at.anchor - 1, at.focus, at.focus + 1};
        bool found = at.anchor != at.focus;
        for (size_t k = 0; found && k < 4; ++k)
        {
            found = litryn_native_edit_stop_get(now.interaction, view.identity, stops[k],
                                                &ends[k]) == LITRYN_OK &&
                    (k % 2 == 0 || ends[k].logical == ends[k - 1].logical);
        }
        beside += found;
        CHECK(!found ||
              (target_of(d.session, stops[1], stops[3], &at) && reading_says(&d, at, told)));
        CHECK(document_close(&d));
    }
    CHECK(beside == 6);
    printf("PASS the link and the table round a caret or words in %zu texts\n", COUNT(texts));
    return true;
}

/* A link command, its text between marks (test_marked_commands.h). */
typedef struct link_row
{
    const char *target; /* NULL: the links taken away. */
    const char *head;
    const char *before;
    const char *after;                /* NULL: refused, */
    litryn_live_edit_refusal refusal; /* for this. */
    const char *source;               /* After it given in Source, where it is not `after`. */

    enum
    {
        ANYWHERE = 0,
        ON_PAGE,
        IN_SOURCE /* No page shows the place. */
    } given;
} link_row;

/* Link, Edit Link and Remove Link (EDITING "Links"), on the page and in Source: the words become
 * one link in each paragraph and the caret stands behind it, where a link was its target alone
 * changes, at a caret in other text a link says its target, and the links reached go, their text
 * and their other options staying. */
static bool link_commands(void)
{
#define SITE "https://a.example/a"
    static const link_row rows[] = {
        {.target = SITE,
         .before = "One ‹two› three.",
         .after = "One \\link(\"" SITE "\"){two}‹› three."},
        {.target = "text",
         .before = "One ‹two›¶Three.",
         .after = "One \\link(text){two‹›}¶Three.",
         .source = "One \\link(text){two}‹›¶Three."},
        {.target = "text",
         .before = "O‹ne¶\\heading[[Tw›o]]",
         .after = "O\\link(text){ne}¶\\heading{\\link(text){Tw}‹›o}"},
        {.target = "text",
         .before = "\\marking{One ‹two› three}",
         .after = "\\marking{One \\link(text){two}‹› three}"},
        {.target = SITE,
         .before = "One \\link(text, color: red){t‹w›o} three.",
         .after = "One \\link(\"" SITE "\", color: red){t‹w›o} three."},
        {.target = SITE,
         .head = "\\paginate(text, header: {",
         .before = "One \\link(text){t‹›wo}}){Three.",
         .after = "One \\link(\"" SITE "\"){t‹›wo}}){Three."},
        {.target = NULL,
         .head = "\\paginate(text, footer: (first: {",
         .before = "One \\link(text){t‹›wo}})){Three.",
         .after = "One t‹›wo})){Three."},
        {.target = "mailto:\"a\"@b.example",
         .before = "One \\link(color: red, target: text){t‹›wo} three.",
         .after = "One \\link(color: red, target: \"mailto:\\\"a\\\"@b.example\"){t‹›wo} three."},
        {.target = "text",
         .before = "‹One \\link(\"" SITE "\"){two} and \\link(\"https:b\"){three}› four.",
         .after = "\\link(text){One two and three}‹› four."},
        {.target = "https://a.example/{a}",
         .before = "One‹› two.",
         .after = "One\\link(\"https://a.example/{a}\"){https://a.example/\\{a\\}}‹› two."},
        {.target = "text",
         .before = "One‹›",
         .after = "One\\link(text){text‹›}",
         .source = "One\\link(text){text}‹›"},
        {.target = "text",
         .before = "‹›",
         .after = "⏎\\link(text){text‹›}",
         .source = "⏎\\link(text){text}‹›"},
        {.target = "text",
         .before = "One.¶‹›\\blankline¶Two.",
         .after = "One.¶\\link(text){text‹›}¶Two.",
         .given = ON_PAGE},
        {.target = "text",
         .before = "\\table{⏎\\row{A‹›a | \\cell{B}}⏎}",
         .after = "\\table{⏎\\row{A\\link(text){text}‹›a | \\cell{B}}⏎}"},
        {.target = "text",
         .before = "One \\li‹›nk(home){two} three.",
         .after = "One \\link(text){‹›two} three.",
         .given = IN_SOURCE},

        {.target = NULL, .before = "One \\link(text){t‹›wo} three.", .after = "One t‹›wo three."},
        {.target = NULL,
         .before = "On‹e \\link(text){two}¶\\link(text, color: red, underline: true){Thr›ee} four.",
         .after = "On‹e two¶\\format(color: red, underline: true){Thr›ee} four."},
        {.target = NULL,
         .before = "One \\link(text)[[t‹›wo {b} \\c]] three.",
         .after = "One t‹›wo \\{b\\} \\\\c three."},
        {.target = NULL, .before = "One.⏎\\link(text){-- ‹›two}", .after = "One.⏎\\-- ‹›two"},
        {.target = NULL,
         .before = "\\table{⏎\\row{\\link(text)[[A‹›a | b]] | c}⏎}",
         .after = "\\table{⏎\\row{A‹›a \\| b | c}⏎}"},
        {.target = NULL,
         .before = "One \\nosuch{x} \\link(text){t‹›wo}.",
         .after = "One \\nosuch{x} t‹›wo."},

        {.target = NULL, .before = "One t‹›wo.", .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_NONE},
        {.target = NULL, .before = "One ‹two›.", .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_NONE},
        {.target = NULL,
         .before = "One \\link( -- why⏎text){t‹›wo} three.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_COMMENT},
        {.target = "www.a.example",
         .before = "One ‹two›.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_TARGET},
        {.target = "", .before = "One ‹two›.", .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_TARGET},
        {.target = "https:\n",
         .before = "One ‹two›.",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_TARGET},
        {.target = "text",
         .before = "\\verbatim{⏎a ‹b› c⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE},
        {.target = "text",
         .before = "\\verbatim{⏎a ‹›b c⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE},
        {.target = "text",
         .before = "One \\link(home){‹›}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE,
         .given = IN_SOURCE},
        {.target = "text",
         .before = "\\list{‹›⏎\\item{A}⏎}",
         .refusal = LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE,
         .given = IN_SOURCE},
    };
#undef SITE
    size_t made = 0, refused = 0, failed = 0;
    for (size_t i = 0; i < 2 * COUNT(rows); ++i)
    {
        const link_row *const row = &rows[i / 2];
        const bool page = i % 2;
        if (row->given && row->given != (page ? ON_PAGE : IN_SOURCE))
        {
            continue;
        }
        const marked_command command = {
            .given = {.kind = LITRYN_EDITOR_LINK_EDIT,
                      .format_visual = page,
                      .take_away = !row->target,
                      .text = row->target,
                      .length = row->target ? strlen(row->target) : 0},
            .head = row->head ? row->head
                    : strstr(row->before, "\\marking")
                        ? "\\command(marking, takes: inline){return doc.forward(body)}\n"
                          "\\paginate(text){"
                        : "\\let(red: (r: 200, g: 0, b: 0))\n\\paginate(text){",
            .before = row->before,
            .after = !page && row->source ? row->source : row->after,
            .refusal = row->refusal};
        if (!marked_command_holds(&command))
        {
            fprintf(stderr, "the link to %s\n", row->target ? row->target : "nothing");
            ++failed;
        }
        *(row->after ? &made : &refused) += 1;
    }
    CHECK(!failed);
    printf("PASS %zu link commands on the page and in Source write their edits, leave the caret or "
           "the words where they are looked for and go back in one Undo; %zu refused by name\n",
           made, refused);
    return true;
}

/* A link command in a document with a byte order mark, CRLF line endings, a character of two
 * UTF-16 units before its text and a command no document has: it writes its own bytes alone. No
 * memory for a step of it leaves the document, its revision and its history as they were. */
static bool link_commands_whole_or_not(void)
{
#define TEXT(line) \
    "\357\273\277-- \360\235\224\270\r\n\\paginate(t){\r\n\\nosuch{x}\r\n\r\nOne " line "\r\n}" \
    "\r\n"

    static const struct
    {
        const char *target, *source, *after, *to;
    } rows[] = {
        {"t", TEXT("[two"), TEXT("\\link(t){t}[two"), "[two"},
        {"https://a.example", TEXT("\\link(t){a [two\r\nb} c"),
         TEXT("\\link(\"https://a.example\"){a [two\r\nb} c"), "[two"},
        {NULL, TEXT("\\link(t, color: black){a [two\r\nb} c"),
         TEXT("\\color(black){a [two\r\nb} c"), "[two"},
    };

#undef TEXT
    size_t failures = 0;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const litryn_editor_command c = {.kind = LITRYN_EDITOR_LINK_EDIT,
                                         .take_away = !rows[i].target,
                                         .text = rows[i].target,
                                         .length = rows[i].target ? strlen(rows[i].target) : 0};
        CHECK(marked_command_whole_or_not(rows[i].source, c, "[two", rows[i].after, rows[i].to,
                                          &failures));
    }
    printf("PASS %zu link commands write their own bytes alone, or with no memory for one of %zu "
           "steps nothing\n",
           COUNT(rows), failures);
    return true;
}

/* The kinds of the paragraphs a caret or words touch, what each of them is and what one of them at
 * least can be made: a heading's level with it where they are of one, the list nearest round an
 * item, the paragraph at whose start the words end with them, no change for the text a call makes a
 * heading of nor for a caption, code that is no heading, headings whose names keep them from being
 * body text, and the problem a list would be where none of them can be one, in turned cells. */
static bool kinds_read(void)
{
#define PAGE(text) "\\paginate(t){" text "}⏎"
#define KINDS(level, now, can) TOLD(level, "0", "false", now, can)
#define TOLD(level, problem, named, now, can) \
    ",\"kinds\":{\"level\":" level ",\"problem\":" problem ",\"named\":" named ",\"now\":[" now \
    "],\"can\":[" can "]}"
#define FOUR "\"heading\",\"list\",\"numbered-list\",\"quote\""
#define ALL FOUR ",\"body\""
#define TWO "\\heading(level: 2)"
#define TURNED "\\cell(rotation: 90deg)"
#define GIVEN "\\command(marking, takes: inline){return doc.forward(body)}⏎"
    static const char *const texts[][2] = {
        {PAGE("O‹›ne"), KINDS("0", "\"body\"", ALL)},
        {PAGE(TWO "{O‹ne}¶" TWO "{Tw›o}"), KINDS("2", "\"heading\"", ALL)},
        {PAGE("\\heading{O‹ne}¶Tw›o"), KINDS("0", "", ALL)},
        {PAGE("\\heading{O‹ne}¶" TWO "{Tw›o}"), KINDS("0", "\"heading\"", ALL)},
        {PAGE("\\heading{O‹ne}¶›Two"), KINDS("1", "\"heading\"", ALL)},
        {PAGE("\\heading{O‹ne\\endnote{Note}}¶\\endnotes¶\\heading{Tw›o}"),
         KINDS("1", "\"heading\"", ALL)},
        {PAGE("\\heading(one){O‹›ne}"), TOLD("1", "0", "true", "\"heading\"", FOUR)},
        {PAGE("\\heading(one){O‹ne}¶Tw›o"), TOLD("0", "0", "true", "", FOUR)},
        {PAGE("\\heading(level: 2, id: one){O‹ne}¶\\heading{Tw›o}"),
         KINDS("0", "\"heading\"", ALL)},
        {PAGE("\\title{O‹›ne}¶Two"), KINDS("0", "", ALL)},
        {PAGE("\\quote{O‹ne¶Tw›o}"), KINDS("0", "\"quote\"", ALL)},
        {PAGE("\\list{\\item{O‹›ne⏎\\list(kind: numbered){\\item{Two}}}}"),
         KINDS("0", "\"list\",\"body\"", ALL)},
        {PAGE("\\list{\\item{One⏎\\list(kind: numbered){\\item{T‹›wo}}}}"),
         KINDS("0", "\"numbered-list\",\"body\"", ALL)},
        {PAGE("\\list{\\item{O‹ne}\\item{Two}}¶Thr›ee"), KINDS("0", "\"body\"", ALL)},
        {PAGE("\\list{\\item{\\quote{\\heading{O‹›ne}}}}"),
         KINDS("1", "\"heading\",\"list\",\"quote\"", ALL)},
        {PAGE("\\list{\\item[[O‹›ne]]}"), KINDS("0", "\"list\",\"body\"", ALL)},
        {PAGE("\\verbatim{O‹›ne}"), KINDS("0", "", "\"list\",\"numbered-list\",\"quote\"")},
        {PAGE("\\quote{One¶\\verbatim{T‹›wo}}"),
         KINDS("0", "\"quote\"", "\"list\",\"numbered-list\",\"quote\",\"body\"")},
        {PAGE("\\list{\\item{One¶\\verbatim{T‹›wo}}}"),
         KINDS("0", "\"list\"", "\"list\",\"numbered-list\",\"quote\"")},
        {PAGE("\\table{\\row{O‹›ne|Two}}"), KINDS("0", "\"body\"", ALL)},
        {PAGE("\\table{\\row{\\cell{\\heading{O‹›ne}}|Two}}"), KINDS("1", "\"heading\"", ALL)},
        {PAGE("\\table{\\caption{O‹›ne}\\row{Two|Three}}"), KINDS("0", "", "")},
        {PAGE("\\table{\\row{" TURNED "{O‹›ne}|Two}}"),
         TOLD("0", "3155", "false", "\"body\"", "\"heading\",\"quote\",\"body\"")},
        {PAGE("\\table{\\row{" TURNED "{O‹ne}|T›wo}}"), KINDS("0", "\"body\"", ALL)},
        {"\\command(part, takes: inline, returns: blocks){\n"
         "return doc.heading{level = 2, body = doc.forward(body)} }⏎" PAGE("\\part{O‹›ne}"),
         KINDS("2", "\"heading\"", "")},
        {GIVEN PAGE("\\heading{\\marking{O‹›ne}}"), KINDS("1", "\"heading\"", ALL)},
        {GIVEN PAGE("\\list{\\item{\\marking{O‹›ne}}}"), KINDS("0", "\"list\",\"body\"", ALL)},
        {GIVEN PAGE("\\quote{\\marking{O‹›ne}¶Two}"), KINDS("0", "\"quote\"", ALL)},
        {GIVEN PAGE("\\table{\\caption{\\marking{O‹›ne}}\\row{Two|Three}}"), KINDS("0", "", "")},
    };
#undef GIVEN
#undef TURNED
#undef TWO
#undef ALL
#undef FOUR
#undef TOLD
#undef KINDS
#undef PAGE
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        static document d;
        static char source[sizeof(((marked_text *)0)->bytes) + 1];
        litryn_live_edit_target from, to, at;
        CHECK(marked_open(&d, texts[i][0], source, sizeof(source)) && ready(d.session));
        if (!byte_stop(d.session, d.from, &from) || !byte_stop(d.session, d.to, &to) ||
            !target_of(d.session, from.anchor, to.focus, &at) || !reading_says(&d, at, texts[i][1]))
        {
            fprintf(stderr, "of %s\n", source);
            return false;
        }
        CHECK(document_close(&d));
    }
    printf("PASS the kinds of the paragraphs taken in %zu texts\n", COUNT(texts));
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(table_holds());
    SESSION_CASE(values_read());
    SESSION_CASE(spaces_read());
    SESSION_CASE(indents_read());
    SESSION_CASE(refusals_told());
    SESSION_CASE(caret_refusals_told());
    SESSION_CASE(untrusted_carets_read());
    SESSION_CASE(kept_formats_read());
    SESSION_CASE(empty_carets_read());
    SESSION_CASE(links_read());
    SESSION_CASE(link_commands());
    SESSION_CASE(link_commands_whole_or_not());
    SESSION_CASE(kinds_read());
    SESSION_CASE(typed_allocations());
    SESSION_CASE(random_case(1));
    SESSION_CASE(random_case(401));
    SESSION_CASE(random_case(801));
    SESSION_CASE(typed_case(1));
    SESSION_CASE(typed_case(301));
    return passed;
}

/* The cases, or with --random or --typed SEED COUNT the texts of that many seeds. */
int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    const bool random = argc == 4 && !strcmp(argv[1], "--random");
    const bool typed = argc == 4 && !strcmp(argv[1], "--typed");
    const litryn_u64 seed = random || typed ? strtoull(argv[2], NULL, 10) : 0;
    const size_t count = random || typed ? strtoul(argv[3], NULL, 10) : 0;
    const int result = random  ? !random_texts(seed, count)
                       : typed ? !typed_texts(seed, count)
                               : run_case_lists(argc, argv, session_cases, NULL, &fonts);
    session_families_close(faces);
    return result;
}
