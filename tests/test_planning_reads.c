/* What planning an edit made on the page reads of the document, counted: the same at any
 * length of the text, near its start and near its end, with few pages in view and with many. An
 * edit whose plan reads the document's graph is not among them: that is built whole
 * (EDITOR_PERFORMANCE "Planning an edit").
 *
 * `--table` prints the counts: for each edit and kind of record a column for each place and view,
 * the lengths side by side in it. */
#include "counted_reads.h"
#include "page_demand.h"
#include "test_editor_session.h"

enum
{
    LENGTHS = 3,
    PLACES = 2, /* Near the start, near the end. */
    VIEWS = 2,  /* 4 and 20 pages in view. */
    KINDS = 4,  /* Syntax records, authored records, cells, bytes of the source. */
    CAP = 2u << 20
};

/* 17, 104 and 265 pages. */
static const size_t lengths[LENGTHS] = {247, 1545, 3955};
static const size_t views[VIEWS] = {4, 20};

/* How many more records of each kind an edit's plan may read in one of these texts than in another:
 * none of the syntax tree, and a step more of each search by halves where a text is twice as long.
 * Reading a text's paragraphs one after another would read 1,298 more in the second. Of the
 * source's bytes, only the longer numbers by which later paragraphs name themselves. */
static const size_t steps[KINDS] = {0, 480, 48, 16};

typedef enum text_shape
{
    SHAPE_MIXED,  /* Prose with a heading, a list, a quote and code in every thirty paragraphs. */
    SHAPE_BLOCK,  /* All in one \\block. */
    SHAPE_NESTED, /* All in a \\block in a \\block. */
    SHAPE_LIST,   /* All the items of one list. */
    SHAPES
} text_shape;

static const char *const shape_names[SHAPES] = {"prose", "a block", "a block in a block", "a list"};
/* The longest is laid out in prose alone. */
static const size_t shape_lengths[SHAPES] = {LENGTHS, LENGTHS - 1, LENGTHS - 1, LENGTHS - 1};
static const char *const kind_names[KINDS] = {"syntax", "authored", "cells", "bytes"};

static char source[CAP];

static size_t put(size_t at, const char *text)
{
    const size_t n = strlen(text);
    if (at + n >= CAP)
    {
        return CAP;
    }
    memcpy(source + at, text, n + 1);
    return at + n;
}

/* A text of `paragraphs` paragraphs, each naming itself by its number; its length, 0 where it does
 * not fit. */
static size_t text_make(text_shape shape, size_t paragraphs)
{
    static const char body[] =
        "Typography begins with words and spaces. A paragraph can choose its lines together so "
        "that a short word on one line leaves more room for the next sentence. The native engine "
        "measures every glyph from the supplied font.";
    static const char *const opens[SHAPES] = {
        "", "\\block(font-size: 12pt){\n\n",
        "\\block(font-size: 12pt){\n\n\\block(align: justify){\n\n", "\\list{\n"};
    static const char *const closes[SHAPES] = {"", "}\n\n", "}\n\n}\n\n", "}\n\n"};
    size_t at =
        put(0, "\\style(basic, font-family: \"Tinos\", font-size: 12pt, language: \"en-us\","
               " align: justify, hyphenate: true)\n\\document(style: basic)\n"
               "\\paginate(text, margin: (top: 0.75in, right: 1in, bottom: 0.75in, left: "
               "1in)){\n\n");
    at = put(at, opens[shape]);
    for (size_t i = 0; i < paragraphs; ++i)
    {
        char one[1024];
        const unsigned long k = (unsigned long)(i - i % 30);
        const size_t m = shape == SHAPE_MIXED ? i % 30 : 0;
        if (shape == SHAPE_LIST)
        {
            snprintf(one, sizeof(one), "\\item{Paragraph %lu. %s}\n", (unsigned long)i, body);
        }
        else if (m == 5)
        {
            snprintf(one, sizeof(one), "\\heading{Heading %lu has a few words}\n\n", k);
        }
        else if (m == 12)
        {
            snprintf(one, sizeof(one),
                     "\\list{\n  \\item{First %lu item has words.}\n  \\item{Second %lu item has "
                     "words.}\n  \\item{Third %lu item has words.}\n}\n\n",
                     k, k, k);
        }
        else if (m == 20)
        {
            snprintf(one, sizeof(one), "\\quote{Quoted %lu words stand here. %s}\n\n", k, body);
        }
        else if (m == 24)
        {
            snprintf(one, sizeof(one), "Code %lu runs \\verb{make all} there. %s\n\n", k, body);
        }
        else if (m == 27)
        {
            snprintf(one, sizeof(one), "\\verbatim{\n  first %lu line\n    second line\n}\n\n", k);
        }
        else if (m == 4)
        {
            snprintf(one, sizeof(one), "Paragraph %lu. %s Before heading %lu.\n\n",
                     (unsigned long)i, body, k);
        }
        else if (m == 6 || m == 13 || m == 21)
        {
            snprintf(one, sizeof(one), "After %s %lu the text goes on. %s\n\n",
                     m == 6    ? "heading"
                     : m == 13 ? "list"
                               : "quote",
                     k, body);
        }
        else
        {
            snprintf(one, sizeof(one), "Paragraph %lu. %s\n\n", (unsigned long)i, body);
        }
        at = put(at, one);
    }
    at = put(put(at, closes[shape]), "}\n");
    return at < CAP ? at : 0;
}

typedef struct plan
{
    const char *name;
    /* The text it is made in, `#` the paragraph's number: `^` the caret, `$` a selection's other
     * end. */
    const char *at;
    unsigned shapes; /* A bit for each text it stands in. */
    litryn_editor_command command;
} plan;

#define EDIT(action_, text_) \
    {.kind = LITRYN_EDITOR_VISUAL_EDIT, \
     .action = (action_), \
     .text = (text_), \
     .length = sizeof(text_) - 1}
#define BACKSPACE EDIT(LITRYN_LIVE_EDIT_DELETE_BACKWARD, "")
#define SIZE_20PT \
    { \
        .kind = LITRYN_EDITOR_PARAGRAPH_FIELDS, .furniture_field = LITRYN_LIVE_PARAGRAPH_SET, \
        .frame_fields = 1, .format_visual = true, \
        .property = {.field = LITRYN_PRESENTATION_SIZE, \
                     .size = {{5, 18, false}, {0, 1, false}}, \
                     .unit = LITRYN_PUBLISHING_UNIT_PT} \
    }
#define KIND(kind_) \
    {.kind = LITRYN_EDITOR_PARAGRAPH_KIND, \
     .format_visual = true, \
     .paragraph_kind = (kind_), \
     .level = 1}

enum
{
    IN_PROSE = 1u << SHAPE_MIXED,
    IN_LIST = 1u << SHAPE_LIST,
    IN_ANY = (1u << SHAPES) - 1,
    NO_LIST = IN_ANY & ~IN_LIST
};

static const plan plans[] = {
    {"a letter", "Paragraph #. Typo^", IN_ANY, EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "x")},
    {"Enter", "Paragraph #. Typo^", IN_ANY, EDIT(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, "")},
    {"Backspace in a word", "Paragraph #. Typo^", IN_ANY, BACKSPACE},
    {"Backspace joining two paragraphs", "\n^Paragraph #.", NO_LIST, BACKSPACE},
    {"Backspace at an item", "\\item{^Paragraph #.", IN_LIST, BACKSPACE},
    {"Delete joining two items", "font.^}\n\\item{Paragraph #.", IN_LIST,
     EDIT(LITRYN_LIVE_EDIT_DELETE_FORWARD, "")},
    {"Backspace joining a heading", "\\heading{^Heading # ", IN_PROSE, BACKSPACE},
    {"Backspace after a heading", "\n^After heading # ", IN_PROSE, BACKSPACE},
    {"Delete before a heading", "Before heading #.^", IN_PROSE,
     EDIT(LITRYN_LIVE_EDIT_DELETE_FORWARD, "")},
    {"Backspace in a list's first item", "\\item{^First # ", IN_PROSE, BACKSPACE},
    {"Backspace joining an item", "\\item{^Second # ", IN_PROSE, BACKSPACE},
    {"Backspace after a list", "\n^After list # ", IN_PROSE, BACKSPACE},
    {"Backspace joining a quote", "\\quote{^Quoted # ", IN_PROSE, BACKSPACE},
    {"Backspace after a quote", "\n^After quote # ", IN_PROSE, BACKSPACE},
    {"a letter in code", "Code # runs \\verb{make^", IN_PROSE,
     EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "x")},
    {"Backspace in code", "Code # runs \\verb{make^", IN_PROSE, BACKSPACE},
    {"a brace in code", "Code # runs \\verb{make^", IN_PROSE,
     EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "{")},
    {"a letter in a listing", "  first # line^", IN_PROSE,
     EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "x")},
    {"Enter in a listing", "  first # line^", IN_PROSE, EDIT(LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, "")},
    {"a word deleted", "Paragraph #. $Typography^", IN_ANY, BACKSPACE},
    {"a word typed over", "Paragraph #. $Typography^", IN_ANY,
     EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "xy")},
    {"two paragraphs pasted", "Paragraph #. Typo^", IN_ANY,
     EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "xy\n\nxz")},
    {"a word made strong",
     "Paragraph #. $Typography^",
     IN_ANY,
     {.kind = LITRYN_EDITOR_SET_FORMAT,
      .format_visual = true,
      .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON}},
    {"a word's size", "Paragraph #. $Typography^", IN_ANY, SIZE_20PT},
    {"a paragraph's size", "Paragraph #. Typo^", IN_ANY, SIZE_20PT},
    {"a paragraph made a list", "Paragraph #. Typo^", NO_LIST, KIND(LITRYN_LIVE_KIND_LIST)},
    {"a paragraph made a heading", "Paragraph #. Typo^", IN_ANY, KIND(LITRYN_LIVE_KIND_HEADING)},
};

enum
{
    PLANS = sizeof(plans) / sizeof(*plans)
};

/* The byte `needle` starts at, SIZE_MAX for none. */
static size_t found_at(litryn_editor_session *s, const char *needle)
{
    size_t length = 0;
    const unsigned char *const bytes = litryn_editor_session_bytes(s, &length);
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; ++i)
    {
        if (!memcmp(bytes + i, needle, n))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* The command of `p` at paragraph `k`. */
static bool planned(litryn_editor_session *s, const plan *p, size_t k, litryn_editor_command *out)
{
    char needle[128];
    size_t n = 0;
    size_t caret = 0;
    size_t other = SIZE_MAX;
    for (const char *c = p->at; *c; ++c)
    {
        if (*c == '^')
        {
            caret = n;
        }
        else if (*c == '$')
        {
            other = n;
        }
        else if (*c == '#')
        {
            n += (size_t)snprintf(needle + n, sizeof(needle) - n, "%lu", (unsigned long)k);
        }
        else
        {
            needle[n++] = *c;
        }
    }
    needle[n] = '\0';
    const size_t at = found_at(s, needle);
    litryn_live_edit_target target;
    CHECK(at != SIZE_MAX && byte_stop(s, at + caret, &target));
    if (other != SIZE_MAX)
    {
        litryn_live_edit_target from;
        CHECK(byte_stop(s, at + other, &from) && target_of(s, from.anchor, target.anchor, &target));
    }
    *out = p->command;
    out->target = target;
    return true;
}

typedef size_t counts[KINDS];

/* Makes `p` at paragraph `k` and takes it back; what planning it read is written to `out`. */
static bool plan_count(litryn_editor_session *s, const plan *p, size_t k, litryn_u64 *sequence,
                       counts out)
{
    litryn_editor_command c;
    litryn_editor_receipt receipt;
    CHECK(planned(s, p, k, &c));
    c.sequence = ++*sequence;
    c.revision = litryn_editor_session_state(s).revision;
    size_t before;
    (void)litryn_editor_session_bytes(s, &before);
    test_reads = (counted_reads){0};
    const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
    out[0] = test_reads.syntax;
    out[1] = test_reads.authored;
    out[2] = test_reads.cells;
    /* The commit copies the whole document once, as the new revision's own text. */
    size_t after;
    (void)litryn_editor_session_bytes(s, &after);
    const size_t own = before < after ? before : after;
    out[3] = test_reads.source > own ? test_reads.source - own : 0;
    CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed &&
          receipt.repeated == c.repeats && ready(s));
    for (unsigned step = 0; step <= c.repeats; ++step)
    {
        const litryn_editor_command undo = {.kind = LITRYN_EDITOR_UNDO,
                                            .sequence = ++*sequence,
                                            .revision = litryn_editor_session_state(s).revision};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    return ready(s);
}

/* Four independent inputs can share one admission of their paragraph. They leave four Undo
 * steps. Even with source beside the text, the per-input owner checks together must read
 * less of the authored result than a second complete edit. */
static bool separate_inputs(litryn_editor_session *s, litryn_u64 *sequence)
{
    static const plan insertions[] = {
        {.at = "Paragraph 0. Typo^",
         .command = EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "Northern winds blow.")},
        {.at = "Paragraph 1. Typo^",
         .command = EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "Northern winds blow.")},
        {.at = "Paragraph 1. Typography ends here.^",
         .command = EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "Northern winds blow.")},
        {.at = "^Paragraph 0. Typography begins",
         .command = EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, "NorthernWindsBlow.")},
    };
    for (size_t copied = 0; copied <= 1; ++copied)
    {
        const litryn_live_input_end ends[] = {{5, 5 * copied}, {8, 8 * copied}, {14, 14 * copied}};
        for (size_t place = 0; place < sizeof(insertions) / sizeof(*insertions); ++place)
        {
            plan offer = insertions[place];
            if (copied)
            {
                offer.command.source = offer.command.text;
                offer.command.source_length = offer.command.length;
            }
            counts one;
            counts four;
            CHECK(plan_count(s, &offer, place, sequence, one) && bytes_are(s, source));
            offer.command.repeats = 3;
            offer.command.cuts = ends;
            CHECK(plan_count(s, &offer, place, sequence, four) && bytes_are(s, source));
            if (four[1] >= 2 * one[1])
            {
                fprintf(stderr, "%s one input %zu authored reads, four %zu\n", offer.at, one[1],
                        four[1]);
            }
            CHECK(four[1] < 2 * one[1]);
        }
    }
    return true;
}

/* Asking whether a space might open a comment or a bar might divide cells needs the mode of
 * the containing body. No inline sibling before the word owns that mode: *more is what an edit
 * after `commands` of them reads of the syntax tree beyond one before them. */
static bool after_inline_commands(bool block, size_t commands, size_t *more)
{
    CHECK(text_make(SHAPE_MIXED, 1));
    const char *before = strstr(source, "Paragraph 0.");
    CHECK(before);
    size_t n = put((size_t)(before - source), block ? "\\block(align: start){" : "");
    n = put(n, "Paragraph 0. Typography begins here. ");
    for (size_t i = 0; i < commands; ++i)
    {
        n = put(n, "Some \\strong{more} words. ");
    }
    n = put(n, "Paragraph 1. Typography ends here.");
    n = put(n, block ? "}\n}\n" : "\n}\n");
    CHECK(n < CAP);
    litryn_live_native_policy native = worker_policy(false);
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    test_allocator_state memory = {.unfilled = true};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy, source,
                                                  n, NULL, 0, NULL, &s) == LITRYN_OK &&
          ready(s));
    litryn_u64 sequence = 0;
    const plan input = {.at = "Paragraph #. Typo^",
                        .command = EDIT(LITRYN_LIVE_EDIT_REPLACE_RANGE, " a|")};
    counts read[PLACES];
    for (size_t place = 0; place < PLACES; ++place)
    {
        CHECK(plan_count(s, &input, place, &sequence, read[place]) && bytes_are(s, source));
    }
    CHECK(separate_inputs(s, &sequence));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    *more = read[1][0] - read[0][0];
    return true;
}

static bool beside_inline_commands(bool block)
{
    size_t few;
    size_t many;
    CHECK(after_inline_commands(block, 64, &few) && after_inline_commands(block, 1024, &many));
    if (few != many)
    {
        fprintf(stderr, "%s syntax reads more after 64 and 1,024 inline commands: %zu and %zu\n",
                block ? "block" : "prose", few, many);
    }
    CHECK(few == many);
    return true;
}

/* Paragraph `k` of prose, with `phrase` in it, written at byte `at` of the text. */
static size_t phrase_put(size_t at, size_t k, const char *phrase)
{
    char line[200];
    (void)snprintf(line, sizeof(line),
                   "Paragraph %zu. Typography begins with %s and the spaces between them, one line "
                   "after another.\n\n",
                   k, phrase);
    return at < CAP ? put(at, line) : at;
}

/* A document declaring `declared` commands, then a text of `paragraphs` paragraphs of prose, each
 * calling one of them where `called`, else of every kind (text_make); its length, 0 where it does
 * not fit. */
static size_t declared_make(size_t declared, size_t paragraphs, bool called)
{
    static const char command[] = "\\command(c000, inputs: (size: 2pt, tone: \"a\"), takes: "
                                  "inline){ return body }\n";
    const size_t one = sizeof(command) - 1;
    size_t text = called ? put(0, "\\paginate(t){\n") : text_make(SHAPE_MIXED, paragraphs);
    for (size_t k = 0; called && k < paragraphs; ++k)
    {
        char phrase[32];
        (void)snprintf(phrase, sizeof(phrase), "\\c%03zu{words}", k % declared);
        text = phrase_put(text, k, phrase);
    }
    text = called && text < CAP ? put(text, "}\n") : text;
    if (!text || text + declared * one >= CAP)
    {
        return 0;
    }
    memmove(source + declared * one, source, text + 1);
    for (size_t k = 0; k < declared; ++k)
    {
        char *at = source + k * one;
        memcpy(at, command, one);
        for (size_t digit = 0, left = k; digit < 3; ++digit, left /= 10)
        {
            *(strchr(at, ',') - 1 - digit) = (char)('0' + left % 10);
        }
    }
    return text + declared * one;
}

/* A publication as a host makes it that asks for the languages first, to have their hyphenation
 * packs. */
static bool asked_ready(litryn_editor_session *s)
{
    litryn_vector tags;
    CHECK(litryn_vector_init(&tags, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const litryn_result r = litryn_editor_session_languages(s, &tags);
    litryn_vector_destroy(&tags);
    return r == LITRYN_OK && ready(s);
}

/* What a letter typed in the first paragraph of the document made last, `length` bytes and after
 * them the `part` of the file "part.litryn", reads of it: for its commitment, `read`, and for the
 * publication after that, `published`; and how much of the document's graph that publication looks
 * at, `walked`. */
static bool letter_counts(size_t length, size_t part, counts read, counts published, size_t *walked)
{
    static const char path[] = "part.litryn";
    const litryn_live_file file = {path, sizeof(path) - 1, source + length, part};
    litryn_live_native_policy native = worker_policy(false);
    litryn_stage_work work = {0};
    native.work = &work;
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    test_allocator_state memory = {.unfilled = true};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy, source,
                                                  length, &file, part != 0, NULL, &s) == LITRYN_OK);
    litryn_u64 sequence = 0;
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {.kind = LITRYN_EDITOR_TRUST,
                                         .sequence = ++sequence,
                                         .revision = litryn_editor_session_state(s).revision};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && asked_ready(s));
    litryn_editor_command letter;
    CHECK(plan_count(s, &plans[0], 0, &sequence, read) && planned(s, &plans[0], 0, &letter));
    letter.sequence = ++sequence;
    letter.revision = litryn_editor_session_state(s).revision;
    CHECK(litryn_editor_session_execute(s, &letter, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    test_reads = (counted_reads){0};
    work = (litryn_stage_work){0};
    CHECK(asked_ready(s));
    *walked = work.stage[LITRYN_STAGE_GRAPH].walked;
    published[0] = test_reads.syntax;
    published[1] = test_reads.authored;
    published[2] = test_reads.cells;
    published[3] = test_reads.source;
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return true;
}

/* What is declared before a text is no part of typing in it, whether the text calls it or not: a
 * letter's commitment and the publication after it read as much of a document declaring 400
 * commands as of one declaring 4, and look at as much of its graph. Nor are the other paragraphs'
 * calls. */
static bool beside_declarations(void)
{
    static const struct
    {
        size_t declared, paragraphs;
        bool called;
        const char *name;
    } documents[] = {{4, 30, false, "4 commands"},
                     {400, 30, false, "400 commands"},
                     {4, 30, true, "4 commands, called"},
                     {400, 30, true, "400 commands, called"},
                     {4, 900, true, "4 commands, called in 900 paragraphs"}};

    enum
    {
        DOCUMENTS = sizeof(documents) / sizeof(*documents)
    };

    counts read[DOCUMENTS];
    counts published[DOCUMENTS];
    size_t walked[DOCUMENTS];
    bool level = true;
    for (size_t i = 0; i < DOCUMENTS; ++i)
    {
        const size_t length =
            declared_make(documents[i].declared, documents[i].paragraphs, documents[i].called);
        CHECK(length && letter_counts(length, 0, read[i], published[i], &walked[i]));
        const size_t few = documents[i].called ? 2 : 0;
        if (walked[i] > walked[few] + 16)
        {
            fprintf(stderr, "a letter after %s: %zu of the graph looked at, after %s %zu\n",
                    documents[i].name, walked[i], documents[few].name, walked[few]);
            level = false;
        }
        for (size_t kind = 0; kind < KINDS; ++kind)
        {
            const bool same = read[i][kind] <= read[few][kind] + steps[kind];
            if (!same || (kind == 1 && published[i][kind] > published[few][kind] + steps[kind]))
            {
                fprintf(stderr,
                        "a letter after %s: %zu %s read, after %s %zu; published %zu, %zu\n",
                        documents[i].name, read[i][kind], kind_names[kind], documents[few].name,
                        read[few][kind], published[i][kind], published[few][kind]);
                level = false;
            }
        }
    }
    return level;
}

/* Nor is what the other paragraphs hold any part of it: the publication after a letter reads as
 * much of 900 paragraphs that each have an option, maths or code in them as of 30, and looks at as
 * much of their graph; nor where they are those of another file of its book. */
static bool beside_phrases(void)
{
    enum
    {
        FAMILY = 0
    };

    static const char *const phrases[] = {[FAMILY] = "\\format(font-family: \"Tinos\"){words}",
                                          "\\format(font-size: 12pt){words}",
                                          "\\format(font-weight: 600){words}",
                                          "\\format(language: \"da\"){words}",
                                          "\\(x^2 + y\\)",
                                          "\\verb{words}"};
    litryn_vector maths;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &maths));
    const litryn_font_resource saved = session_native.math_font;
    session_native.math_font = (litryn_font_resource){.bytes = maths.data, .length = maths.length};
    bool level = true;
    const size_t each = sizeof(phrases) / sizeof(*phrases);
    for (size_t p = 0; p < each + 1; ++p)
    {
        const bool book = p == each;
        const char *phrase = phrases[book ? FAMILY : p];
        counts read[2];
        counts published[2];
        size_t walked[2];
        for (size_t i = 0; i < 2; ++i)
        {
            size_t text = book ? put(0, "\\include(\"part.litryn\")\n") : 0;
            text = put(text, "\\paginate(t){\n");
            text = book ? put(phrase_put(text, 0, phrase), "}\n") : text;
            const size_t own = text;
            text = book ? put(text, "\\paginate(part){\n") : text;
            for (size_t k = 0; k < (i ? 900u : 30u); ++k)
            {
                text = phrase_put(text, k, phrase);
            }
            text = text < CAP ? put(text, "}\n") : text;
            CHECK(text < CAP && letter_counts(book ? own : text, book ? text - own : 0, read[i],
                                              published[i], &walked[i]));
        }
        if (published[1][1] > published[0][1] + steps[1] || walked[1] > walked[0] + 16)
        {
            fprintf(stderr,
                    "a letter beside %s%s: %zu authored records read of 900 paragraphs, %zu of 30; "
                    "of the graph %zu, %zu\n",
                    phrase, book ? " in another file" : "", published[1][1], published[0][1],
                    walked[1], walked[0]);
            level = false;
        }
    }
    session_native.math_font = saved;
    litryn_vector_destroy(&maths);
    return level;
}

/* The page of paragraph `k`, exact or pending. */
static bool page_of(litryn_editor_session *s, size_t k, size_t *page)
{
    char name[64];
    snprintf(name, sizeof(name), "Paragraph %lu. Typo", (unsigned long)k);
    const size_t at = found_at(s, name);
    CHECK(at != SIZE_MAX);
    const litryn_editor_command q = {
        .revision = litryn_editor_session_state(s).revision, .from = at, .to = at};
    litryn_editor_receipt receipt;
    if (litryn_editor_session_reveal(s, &q, &receipt) == LITRYN_OK)
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        litryn_native_edit_stop stop;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK &&
              litryn_native_edit_stop_get(snap.interaction, view.identity, receipt.reveal.anchor,
                                          &stop) == LITRYN_OK);
        *page = stop.page;
        return true;
    }
    CHECK(receipt.reveal_page);
    *page = receipt.reveal_page - 1;
    return true;
}

/* Every plan's counts in one text, at each place with each view. */
static bool text_counts(text_shape shape, size_t length, counts out[PLACES][VIEWS][PLANS])
{
    const size_t paragraphs = lengths[length];
    const size_t n = text_make(shape, paragraphs);
    CHECK(n);
    litryn_live_native_policy native = worker_policy(false);
    some_pages(&native.demand, 1);
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    test_allocator_state memory = {.unfilled = true};
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy, source,
                                                  n, NULL, 0, NULL, &s) == LITRYN_OK &&
          ready(s));
    /* The counter must see a node read by identity as well as a cursor read. */
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK);
    const litryn_syntax_tree *syntax = litryn_live_syntax(snap.owner);
    litryn_syntax_node_info root;
    test_reads = (counted_reads){0};
    CHECK(syntax &&
          litryn_syntax_tree_node(syntax, litryn_syntax_tree_root(syntax), &root) == LITRYN_OK &&
          test_reads.syntax == 1);
    litryn_u64 sequence = 0;
    for (size_t place = 0; place < PLACES; ++place)
    {
        const size_t k = place ? paragraphs * 9 / 10 / 30 * 30 : 60;
        size_t page;
        CHECK(page_of(s, k, &page));
        for (size_t view = 0; view < VIEWS; ++view)
        {
            const size_t before = views[view] / 2 - 1;
            native.demand.built[0].first = page > before ? page - before : 0;
            some_pages(&native.demand, native.demand.built[0].first + views[view]);
            CHECK(ready(s));
            for (size_t p = 0; p < PLANS; ++p)
            {
                if (plans[p].shapes & 1u << shape)
                {
                    CHECK(plan_count(s, &plans[p], k, &sequence, out[place][view][p]));
                }
            }
        }
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return true;
}

/* What one edit's plan read in the texts of a shape, all printed with `table`: whether it is the
 * same in each, but for the steps of its searches. */
static bool level(text_shape shape, const plan *p, size_t at,
                  counts read[LENGTHS][PLACES][VIEWS][PLANS], bool table)
{
    bool same = true;
    for (size_t kind = 0; kind < KINDS; ++kind)
    {
        size_t least = SIZE_MAX;
        size_t most = 0;
        if (table)
        {
            printf("%-20s %-34s %-9s", shape_names[shape], p->name, kind_names[kind]);
        }
        for (size_t i = 0; i < PLACES * VIEWS; ++i)
        {
            for (size_t length = 0; length < shape_lengths[shape]; ++length)
            {
                const size_t n = read[length][i / VIEWS][i % VIEWS][at][kind];
                least = n < least ? n : least;
                most = n > most ? n : most;
                if (table)
                {
                    printf("%s%6zu", length ? " " : " | ", n);
                }
            }
        }
        if (table)
        {
            printf("\n");
        }
        if (most - least > steps[kind])
        {
            fprintf(stderr, "%s in %s: %zu to %zu %s read to plan it\n", p->name,
                    shape_names[shape], least, most, kind_names[kind]);
            same = false;
        }
    }
    return same;
}

int main(int argc, char **argv)
{
    static counts read[LENGTHS][PLACES][VIEWS][PLANS];
    test_allocator_state fonts = {0};
    const bool table = argc > 1 && !strcmp(argv[1], "--table");
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    bool passed = beside_inline_commands(false) && beside_inline_commands(true) &&
                  beside_declarations() && beside_phrases();
    for (text_shape shape = 0; shape < SHAPES; ++shape)
    {
        bool counted = true;
        for (size_t length = 0; counted && length < shape_lengths[shape]; ++length)
        {
            counted = text_counts(shape, length, read[length]);
        }
        for (size_t p = 0; counted && p < PLANS; ++p)
        {
            if (plans[p].shapes & 1u << shape)
            {
                passed = level(shape, &plans[p], p, read, table) && passed;
            }
        }
        passed = passed && counted;
        fflush(stdout);
    }
    litryn_font_opentype_destroy(session_native.fonts);
    if (passed)
    {
        puts(
            "PASS an edit made on the page is planned from the same number of records and bytes at "
            "any length of the text, near its start and its end, with 4 and with 20 pages in view, "
            "however many commands are declared");
    }
    return !passed || fonts.live_count || fonts.metadata_error;
}
