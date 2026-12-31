/* What an item's step one level in or out writes (list_level.h). In a text here each `^` is a place
 * of the selection, before the step and after it. */
#include "list_level.h"
#include "litryn/lexer.h"
#include "source_edits.h"
#include "test.h"
#include <string.h>

/* A document as the planner reads it. */
typedef struct parsed
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} parsed;

static const litryn_source_id id = {95};

enum
{
    PLACES = 8,
    ROOM = 1 << 15
};

static parsed parse(const char *text)
{
    const litryn_allocator a = litryn_allocator_system();
    parsed d;
    CHECK(litryn_source_create(a, text, strlen(text), &d.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(d.tokens, d.source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d.syntax, d.source, d.tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, d.source, d.syntax, id, &d.authored) == LITRYN_OK);
    return d;
}

static void parsed_destroy(parsed *d)
{
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
}

/* The places marked in a text. */
typedef struct marks
{
    size_t at[PLACES], count;
} marks;

static marks unmarked(const char *text, char *out, size_t room)
{
    marks m = {.count = 0};
    size_t length = 0;
    for (; *text; ++text)
    {
        CHECK(length + 1 < room);
        if (*text == '^')
        {
            CHECK(m.count < PLACES);
            m.at[m.count++] = length;
            continue;
        }
        out[length++] = *text;
    }
    out[length] = 0;
    return m;
}

/* What a step makes of a text, or why nothing. */
typedef struct step_change
{
    litryn_source_change made;
    litryn_level_refusal refusal;
} step_change;

static litryn_result level(litryn_allocator a, const parsed *d, const marks *m, bool deeper,
                           bool compact, step_change *out)
{
    litryn_result r = litryn_source_change_init(a, &out->made);
    r = r == LITRYN_OK ? litryn_list_level(a, d->source, 1, d->syntax, m->at, m->count, deeper,
                                           compact, &out->made, &out->refusal)
                       : r;
    return r == LITRYN_OK
               ? litryn_source_change_finish(&out->made, a, d->source, 1, d->syntax, d->authored)
               : r;
}

/* `text` as the change leaves it, its places marked where they are then. */
static void changed(const char *text, const step_change *change, marks *m, char *out, size_t room)
{
    const litryn_source_edit *const edits = change->made.edits.data;
    const size_t count = change->made.edits.length;
    size_t at = 0;
    size_t length = 0;
    for (size_t i = 0; i <= count; ++i)
    {
        const size_t to = i == count ? strlen(text) : edits[i].start;
        const size_t writes = i == count ? 0 : edits[i].insert_length;
        const bool ascends = to >= at && (!i || i == count || to > edits[i - 1].start);
        if (!ascends)
        {
            fprintf(stderr, "an edit at %zu after one of [%zu, %zu):\n%s\n", to, edits[i - 1].start,
                    at, text);
        }
        CHECK(ascends && length + (to - at) + writes < room);
        memcpy(out + length, text + at, to - at);
        length += to - at;
        if (writes)
        {
            memcpy(out + length, edits[i].insert, writes);
        }
        length += writes;
        at = i == count ? to : to + edits[i].delete_length;
    }
    out[length] = 0;
    for (size_t i = 0; i < m->count; ++i)
    {
        m->at[i] = litryn_edits_place(edits, count, m->at[i]);
    }
}

static void marked(const char *text, const marks *m, char *out, size_t room)
{
    size_t length = 0;
    size_t next = 0;
    for (size_t i = 0; i <= strlen(text); ++i)
    {
        for (; next < m->count && m->at[next] <= i; ++next)
        {
            out[length++] = '^';
        }
        CHECK(length + 1 < room);
        out[length++] = text[i];
    }
}

typedef struct level_case
{
    const char *before;
    const char *after; /* NULL where it refuses, */
    litryn_level_refusal refusal;
    bool compact;
    bool back; /* The other step then gives `before` again. */
} level_case;

/* One step of a text, which *shown is then; and that a refused allocation at any place refuses all
 * of it. */
static litryn_level_refusal stepped(const char *before, bool deeper, bool compact, char *shown,
                                    size_t room)
{
    const litryn_allocator a = litryn_allocator_system();
    char text[2048];
    char after[2048];
    marks m = unmarked(before, text, sizeof(text));
    const marks places = m;
    parsed d = parse(text);
    step_change change;
    CHECK(level(a, &d, &m, deeper, compact, &change) == LITRYN_OK);
    CHECK(!change.refusal == !!change.made.edits.length);
    changed(text, &change, &m, after, sizeof(after));
    marked(after, &m, shown, room);
    const litryn_level_refusal refusal = change.refusal;
    litryn_source_change_destroy(&change.made);
    test_allocator_state memory = {0};
    CHECK(level(test_allocator_make(&memory), &d, &places, deeper, compact, &change) == LITRYN_OK);
    litryn_source_change_destroy(&change.made);
    const size_t sites = memory.attempts;
    CHECK(!memory.live_count);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        CHECK(level(test_allocator_make(&memory), &d, &places, deeper, compact, &change) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_source_change_destroy(&change.made);
        CHECK(!memory.live_count);
    }
    parsed_destroy(&d);
    return refusal;
}

static bool case_stands(const level_case *c, bool deeper)
{
    char shown[2048];
    char again[2048];
    const litryn_level_refusal refusal =
        stepped(c->before, deeper, c->compact, shown, sizeof(shown));
    const char *const expected = c->after ? c->after : c->before;
    if (refusal != c->refusal || strcmp(shown, expected) != 0)
    {
        fprintf(stderr, "%s, refusal %d, expected %d\nof       %s\nmade     %s\nexpected %s\n",
                deeper ? "in" : "out", refusal, c->refusal, c->before, shown, expected);
        return false;
    }
    if (c->back && (stepped(shown, !deeper, c->compact, again, sizeof(again)) ||
                    strcmp(again, c->before) != 0))
    {
        fprintf(stderr, "%s and back\nof       %s\nmade     %s\n", deeper ? "in" : "out", c->before,
                again);
        return false;
    }
    return true;
}

static void cases_stand(const level_case *cases, size_t count, bool deeper, const char *what)
{
    size_t failed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        failed += !case_stands(&cases[i], deeper);
    }
    CHECK(!failed);
    printf("PASS %zu %s\n", count, what);
}

#define COUNT(x) (sizeof(x) / sizeof((x)[0]))
#define OPEN "\\paginate(p){\n"
#define CLOSE "\n}\n"

static void steps_in(void)
{
    static const level_case cases[] = {
        /* A new list in the item above, of its list's kind. */
        {.before = OPEN
         "\\list(kind: numbered){\n  \\item{One}\n  \\item{T^wo}\n  \\item{Three}\n}" CLOSE,
         .after = OPEN "\\list(kind: numbered){\n  \\item{One\n    \\list(kind: numbered){\n"
                       "      \\item{T^wo}\n    }\n  }\n  \\item{Three}\n}" CLOSE,
         .back = true},
        {.before = OPEN "\\list(kind:numbered, start:4){\n  \\item{One}\n  \\item{T^wo}\n}" CLOSE,
         .after = OPEN "\\list(kind:numbered, start:4){\n  \\item{One\n    \\list(kind:numbered){\n"
                       "      \\item{T^wo}\n    }\n  }\n}" CLOSE,
         .back = true},
        /* Written on one line. */
        {.before = OPEN "\\list{\\item{One}\\item{T^wo}}" CLOSE,
         .after = OPEN "\\list{\\item{One\n  \\list{\n    \\item{T^wo}\n  }\n}}" CLOSE,
         .back = true},
        /* As far in as the lines round it. */
        {.before = OPEN "\\list{\n\\item{One}\n\\item{T^wo}\n}" CLOSE,
         .after = OPEN "\\list{\n\\item{One\n  \\list{\n    \\item{T^wo}\n  }\n}\n}" CLOSE,
         .back = true},
        {.before = OPEN "\t\\list{\n\t\t\\item{One}\n\t\t\\item{T^wo\n\t\tgoes on}\n\t}" CLOSE,
         .after = OPEN
         "\t\\list{\n\t\t\\item{One\n\t\t  \\list{\n\t\t    \\item{T^wo\n\t\t    goes on}\n"
         "\t\t  }\n\t\t}\n\t}" CLOSE,
         .back = true},
        /* The list that ends the item above takes it, as its items stand and of its kind. */
        {.before = OPEN
         "\\list{\n  \\item{One\n    \\list(kind: numbered){\n      \\item{A}\n    }\n  }\n"
         "  \\item{T^wo}\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    \\list(kind: numbered){\n      \\item{A}\n"
                       "      \\item{T^wo}\n    }\n  }\n}" CLOSE,
         .back = true},
        {.before = OPEN "\\list{\n\\item{One\n\\list{\\item{A}}}\n\\item{T^wo}\n}" CLOSE,
         .after = OPEN "\\list{\n\\item{One\n\\list{\\item{A}\\item{T^wo}}}\n}" CLOSE},
        {.before = OPEN "\\list{\\item{One \\list{\\item{A}}}\\item{T^wo}}" CLOSE,
         .after = OPEN "\\list{\\item{One \\list{\\item{A}\\item{T^wo}}}}" CLOSE,
         .back = true},
        /* One that more text follows does not. */
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n    more\n  }\n"
                  "  \\item{T^wo}\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n    more\n    \\list{\n"
         "      \\item{T^wo}\n    }\n  }\n}" CLOSE,
         .back = true},
        /* With all it holds, and several together. */
        {.before =
             OPEN "\\list{\n  \\item{One}\n  \\item{Two\n    \\list{\n      \\item{A}\n    }\n"
                  "    a^fter\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{Two\n        \\list{\n"
                  "          \\item{A}\n        }\n        a^fter\n      }\n    }\n  }\n}" CLOSE,
         .back = true},
        {.before = OPEN
         "\\list{\n  \\item{One}\n  \\item{T^wo}\n  \\item{Thr^ee}\n  \\item{Four}\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{T^wo}\n      \\item{Thr^ee}\n"
                  "    }\n  }\n  \\item{Four}\n}" CLOSE,
         .back = true},
        {.before = OPEN
         "\\list{\n  \\item{O^ne}\n  \\item{Tw^o\n    \\list{\n      \\item{A^}\n    }\n  }\n"
         "}" CLOSE,
         .after = OPEN "\\list{\n  \\item{O^ne\n    \\list{\n      \\item{Tw^o\n        \\list{\n"
                       "          \\item{A^}\n        }\n      }\n    }\n  }\n}" CLOSE},
        /* Two apart. */
        {.before = OPEN
         "\\list{\n  \\item{One}\n  \\item{T^wo}\n  \\item{Three}\n  \\item{F^our}\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{T^wo}\n    }\n  }\n"
                       "  \\item{Three\n    \\list{\n      \\item{F^our}\n    }\n  }\n}" CLOSE,
         .back = true},
        /* An item in the one above goes in there, and the one after that behind it. */
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n      \\item{B^}\n    }\n"
                  "  }\n  \\item{T^wo}\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{One\n    \\list{\n      \\item{A\n        \\list{\n"
         "          \\item{B^}\n        }\n      }\n      \\item{T^wo}\n    }\n  }\n}" CLOSE},
        /* The first of a list stays, with all it holds. */
        {.before = OPEN "\\list{\n  \\item{O^ne}\n  \\item{Two}\n}" CLOSE,
         .refusal = LITRYN_LEVEL_FIRST},
        {.before = OPEN
         "\\list{\n  \\item{O^ne\n    \\list{\n      \\item{A}\n      \\item{B^}\n    }\n  }\n"
         "}" CLOSE,
         .refusal = LITRYN_LEVEL_FIRST},
        {.before = OPEN "Pl^ain" CLOSE, .refusal = LITRYN_LEVEL_NO_ITEM},
        /* An item above with nothing in it keeps its marker's line. */
        {.before = OPEN "\\list{\n  \\item{}\n  \\item{T^wo}\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{\\blankline\n    \\list{\n      \\item{T^wo}\n    }\n  }\n}" CLOSE,
         .back = true},
        {.before = OPEN "\\list{\n  \\item{One}\n  \\item{^}\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{^}\n    }\n  }\n}" CLOSE,
         .back = true},
        /* Written with its text on lines of its own. */
        {.before = OPEN "\\list{\n  \\item{\n    One\n  }\n  \\item{\n    T^wo\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{\n    One\n    \\list{\n      \\item{\n        T^wo\n      }\n"
                  "    }\n  }\n}" CLOSE,
         .back = true},
        /* Comments stay beside what they stand beside. */
        {.before =
             OPEN "\\list{\n  \\item{One} -- the first\n  \\item{T^wo} -- the second\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    \\list{ -- the first\n"
                       "      \\item{T^wo} -- the second\n    }\n  }\n}" CLOSE,
         .back = true},
        {.before = OPEN "\\list{\n  \\item{One}\n  -- of two\n  \\item{T^wo}\n  -- of three\n"
                        "  \\item{Three}\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      -- of two\n      \\item{T^wo}\n    }\n"
                  "  }\n  -- of three\n  \\item{Three}\n}" CLOSE,
         .back = true},
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A} -- a\n    }\n    -- b\n"
                  "  } -- c\n  \\item{T^wo}\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A} -- a\n    -- b\n"
                       "  -- c\n      \\item{T^wo}\n    }\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n  } -- c\n"
                        "  \\item{T^wo}\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A} -- c\n      \\item{T^wo}\n"
                  "    }\n  }\n}" CLOSE},
        /* A blank line between items goes from the start of a list. */
        {.before = OPEN "\\list{\n  \\item{One}\n\n  \\item{T^wo}\n\n  \\item{Three}\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{T^wo}\n    }\n  }\n\n"
                       "  \\item{Three}\n}" CLOSE},
        /* What a command makes is no item to go under. */
        {.before = OPEN "\\list{\n  \\item{One}\n  \\mine\n  \\item{T^wo}\n}" CLOSE,
         .refusal = LITRYN_LEVEL_FIRST},
        /* In a table's cell. */
        {.before = OPEN "\\table{\\row{\\cell{\\list{\n  \\item{One}\n  \\item{T^wo}\n}}}}" CLOSE,
         .after =
             OPEN "\\table{\\row{\\cell{\\list{\n  \\item{One\n    \\list{\n      \\item{T^wo}\n"
                  "    }\n  }\n}}}}" CLOSE,
         .back = true},
        /* The spacing asked for, where the list above has no options to go by. */
        {.before = OPEN "\\list(kind: bulleted){\\item{A}\\item{B^}}" CLOSE,
         .after =
             OPEN "\\list(kind: bulleted){\\item{A\n  \\list(kind: bulleted){\n    \\item{B^}\n  "
                  "}\n}}" CLOSE,
         .compact = true},
        /* A list that is not closed. */
        {.before = OPEN "\\list{\n  \\item{One}\n  \\item{T^wo}\n",
         .refusal = LITRYN_LEVEL_PROBLEM},
        /* When neither item can move, the unclosed list takes precedence over a first item. */
        {.before = OPEN "\\list{\\item{O^ne}}\n\n\\list{\\item{Two}\\item{Th^ree}",
         .refusal = LITRYN_LEVEL_PROBLEM},
    };
    cases_stand(cases, COUNT(cases), true, "steps in");
}

static void steps_out(void)
{
    static const level_case cases[] = {
        /* What follows it stays as deep, in a list of its own. */
        {.before = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n      \\item{B^}\n"
                        "      \\item{C}\n    }\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n  }\n  \\item{B^\n"
                  "    \\list{\n      \\item{C}\n    }\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{One\n    \\list(kind: numbered){\n      \\item{A^}\n"
                        "      \\item{B}\n    }\n  }\n  \\item{Two}\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{One}\n  \\item{A^\n    \\list(kind: numbered){\n      \\item{B}\n"
         "    }\n  }\n  \\item{Two}\n}" CLOSE},
        /* One that ends with such a list goes on with it. */
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A^\n        \\list{\n"
                  "          \\item{A1}\n        }\n      }\n      \\item{B}\n    }\n  }\n}" CLOSE,
         OPEN
         "\\list{\n  \\item{One}\n  \\item{A^\n    \\list{\n      \\item{A1}\n      \\item{B}\n"
         "    }\n  }\n}" CLOSE},
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A^\n"
                  "        \\list(kind: numbered){\n          \\item{A1}\n        }\n      }\n"
                  "      \\item{B}\n    }\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One}\n  \\item{A^\n    \\list(kind: numbered){\n"
                  "      \\item{A1}\n    }\n    \\list{\n      \\item{B}\n    }\n  }\n}" CLOSE},
        /* The text behind the list goes on in the last that moved: the page's order stays. */
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n      \\item{B^}\n    }\n"
                  "    after\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n  }\n  \\item{B^\n\n"
                  "    after\n  }\n}" CLOSE},
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{B^}\n    }\n\n    after\n  }\n"
                  "}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One}\n  \\item{B^\n\n    after\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\\item{One \\list{\\item{B^}} after}}" CLOSE,
         .after = OPEN "\\list{\\item{One}\\item{B^\n\nafter}}" CLOSE},
        {.before = OPEN
         "\\list{\n  \\item{One\n    \\list{\n      \\item{^}\n    }\n    after\n  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One}\n  \\item{^\\blankline\n\n    after\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{B^\n        \\list{\n"
                        "          \\item{B1}\n        }\n      }\n    }\n    after\n  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One}\n  \\item{B^\n    \\list{\n      \\item{B1}\n    }\n"
                       "    after\n  }\n}" CLOSE},
        /* A comment in a list is one in text only first on its line, a blank behind its hyphens. */
        {.before =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{B^} --b\n      -- c\n    }\n"
                  "    after\n  }\n}" CLOSE,
         OPEN "\\list{\n  \\item{One}\n  \\item{B^\n    -- b\n    -- c\n\n    after\n  }\n}" CLOSE},
        /* Written on one line. */
        {.before = OPEN "\\list{\\item{One \\list{\\item{A^}\\item{B}}}}" CLOSE,
         .after = OPEN "\\list{\\item{One}\\item{A^ \\list{\\item{B}}}}" CLOSE},
        {.before = OPEN "\\list{\\item{\\list{\\item{A^}\\item{B}}}}" CLOSE,
         .after = OPEN "\\list{\\item{A^ \\list{\\item{B}}}}" CLOSE},
        /* The item its list is all of gives way to it. */
        {.before =
             OPEN "\\list{\n  \\item{\n    \\list{\n      \\item{A^}\n      \\item{B}\n    }\n  }\n"
                  "}" CLOSE,
         .after = OPEN "\\list{\n  \\item{A^\n    \\list{\n      \\item{B}\n    }\n  }\n}" CLOSE},
        {.before =
             OPEN "\\list{\n  \\item{\n    -- of a\n    \\list{\n      \\item{A^}\n    }\n  }\n"
                  "}" CLOSE,
         .after = OPEN "\\list{\n  -- of a\n  \\item{A^}\n}" CLOSE},
        {.before =
             OPEN "\\list{\n  \\item(marker: \"x\"){\n    \\list{\n      \\item{A^}\n    }\n  }\n"
                  "}" CLOSE,
         .after = OPEN "\\list{\n  \\item(marker: \"x\"){}\n  \\item{A^}\n}" CLOSE},
        {.before = OPEN
         "\\list{\n  \\item{One}\n  \\item{\\blankline\n    \\list{\n      \\item{A^}\n    }\n"
         "  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One}\n  \\item{}\n  \\item{A^}\n}" CLOSE},
        /* Two levels at once, and one whose list stands in no item. */
        {.before = OPEN
         "\\list{\n  \\item{One\n    \\list{\n      \\item{A\n        \\list{\n"
         "          \\item{A1^}\n        }\n      }\n      \\item{B^}\n    }\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n      \\item{A1^}\n    }\n"
                  "  }\n  \\item{B^}\n}" CLOSE},
        {.before =
             OPEN "\\list{\n  \\item{O^ne\n    \\list{\n      \\item{A^}\n    }\n  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{O^ne}\n  \\item{A^}\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A^}\n      \\item{B}\n"
                        "      \\item{C^}\n      \\item{D}\n    }\n  }\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One}\n  \\item{A^\n    \\list{\n      \\item{B}\n    }\n  }\n"
                  "  \\item{C^\n    \\list{\n      \\item{D}\n    }\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{O^ne}\n}" CLOSE, .refusal = LITRYN_LEVEL_OUTERMOST},
        {.before = OPEN "\\list{\n  \\item{\\quote{\\list{\\item{O^ne}}}}\n}" CLOSE,
         .refusal = LITRYN_LEVEL_OUTERMOST},
        {.before = OPEN "Pl^ain" CLOSE, .refusal = LITRYN_LEVEL_NO_ITEM},
        /* Comments. */
        {.before =
             OPEN "\\list{\n  \\item{One\n    -- in one\n    \\list{ -- the list\n      -- of a\n"
                  "      \\item{A^} -- a\n    }\n  } -- one\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One\n    -- in one\n  } -- the list\n  -- of a\n"
                       "  \\item{A^} -- a\n  -- one\n}" CLOSE},
        {.before = OPEN
         "\\list{\n  \\item{One\n    \\list{\n      \\item{A} -- a\n      \\item{B^} -- b\n"
         "      \\item{C}\n    }\n  }\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{One\n    \\list{\n      \\item{A} -- a\n    }\n  }\n  \\item{B^\n"
         "    \\list{ -- b\n      \\item{C}\n    }\n  }\n}" CLOSE},
        {.before = OPEN
         "\\list{\n  \\item{One \\list{\\item{A} \\item{B^}}} -- one\n  \\item{Two}\n}" CLOSE,
         .after =
             OPEN "\\list{\n  \\item{One \\list{\\item{A}}}\n  \\item{B^} -- one\n  \\item{Two}\n"
                  "}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{\\blankline\n    -- of one\n    \\list{\n"
                        "      \\item{A^}\n    }\n  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{\\blankline\n    -- of one\n  }\n  \\item{A^}\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{One\n    \\list{\n      \\item{A^} -- a\n    }\n"
                        "    \\list{\n      \\item{B^}\n    }\n  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One}\n  \\item{A^\n    -- a\n  }\n  \\item{B^}\n}" CLOSE},
        /* As the lines of their new list. */
        {.before = OPEN "\\list{\n  \\item{One\n    \\list{\\item{A^\n\n        more}\\item{B}}\n"
                        "  }\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{One}\n  \\item{A^\n\n      more\n    \\list{\\item{B}}\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\n  \\item{One\n\\list{\n\\item{A^\n\\list{\n\\item{A1} -- a1\n}}"
                        "\\item{B}\n}\n  }\n}" CLOSE,
         .after = OPEN "\\list{\n  \\item{One}\n  \\item{A^\n  \\list{\n  "
                       "\\item{A1} -- a1\n\\item{B}\n}\n  }\n}" CLOSE},
        {.before = OPEN "\\list{\\item{One\n  \\list{\n    \\item{A^}\n  }}\n  \\item{Two}}" CLOSE,
         .after = OPEN "\\list{\\item{One}\n\\item{A^}\n  \\item{Two}}" CLOSE},
        {.before =
             OPEN "\\list{\n  \\item{\n    One\n    \\list{\n      \\item{\n        A^\n      }\n"
                  "      \\item{B}\n    }\n  }\n}" CLOSE,
         .after = OPEN
         "\\list{\n  \\item{\n    One\n  }\n  \\item{\n    A^\n    \\list{\n      \\item{B}\n"
         "    }\n  }\n}" CLOSE},
    };
    cases_stand(cases, COUNT(cases), false, "steps out");
}

/* What a list, an item or a text holds, in order. */
typedef enum what
{
    LIST,
    ITEM,
    WORDS,
    EMPTY /* A paragraph with nothing in it. */
} what;

enum
{
    PARTS = 1 << 12,
    NONE = -1
};

typedef struct part
{
    what is;
    int first, last, next, before, up;
    bool numbered; /* A list's kind; */
    bool optioned; /* an item's own options; */
    bool literal;  /* its text in a literal group. */
    char name[16];
    size_t place; /* Where the text of an item starts. */
} part;

typedef struct tree
{
    part at[PARTS];
    int count;
} tree;

static litryn_u64 state = 88172645463325252u;

static int draw(int limit)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (int)(state % (litryn_u64)limit);
}

static int made(tree *t, what is, const char *name)
{
    CHECK(t->count < PARTS);
    t->at[t->count] =
        (part){.is = is, .first = NONE, .last = NONE, .next = NONE, .before = NONE, .up = NONE};
    (void)snprintf(t->at[t->count].name, sizeof(t->at[0].name), "%s", name);
    return t->count++;
}

/* `p` put into `up`, after `before` there, or first. */
static int put(tree *t, int up, int before, int p)
{
    part *const at = t->at;
    at[p].up = up;
    at[p].before = before;
    at[p].next = before == NONE ? at[up].first : at[before].next;
    *(before == NONE ? &at[up].first : &at[before].next) = p;
    *(at[p].next == NONE ? &at[up].last : &at[at[p].next].before) = p;
    return p;
}

static int cut(tree *t, int p)
{
    part *const at = t->at;
    *(at[p].before == NONE ? &at[at[p].up].first : &at[at[p].before].next) = at[p].next;
    *(at[p].next == NONE ? &at[at[p].up].last : &at[at[p].next].before) = at[p].before;
    return p;
}

/* `p` and what follows it in its place moved to the end of `up`. */
static void moved(tree *t, int p, int up)
{
    while (p != NONE)
    {
        const int next = t->at[p].next;
        put(t, up, t->at[up].last, cut(t, p));
        p = next;
    }
}

/* A list drawn, its items' texts named in turn, `most` of them. */
static int drawn(tree *t, int level, int *names, int most)
{
    const int list = made(t, LIST, "");
    t->at[list].numbered = draw(3) == 0;
    for (int items = 1 + draw(level ? 3 : 5); items; items = *names < most ? items - 1 : 0)
    {
        char name[16];
        const int item = put(t, list, t->at[list].last, made(t, ITEM, ""));
        t->at[item].optioned = draw(12) == 0;
        t->at[item].literal = draw(12) == 0;
        for (int parts = draw(8) ? 1 + draw(3) : 0; parts; --parts)
        {
            const bool words = !draw(3) || level > 3 || *names >= most || t->at[item].literal ||
                               (t->at[item].first == NONE && draw(8));
            (void)snprintf(name, sizeof(name), "w%d", (*names)++);
            const int one = words ? made(t, WORDS, name) : drawn(t, level + 1, names, most);
            put(t, item, t->at[item].last, one);
            parts = t->at[item].literal ? 1 : parts;
        }
        /* Its marker on a line of its own, where a list opens it. */
        if (t->at[item].first != NONE && t->at[t->at[item].first].is == LIST && draw(2))
        {
            put(t, item, NONE, made(t, EMPTY, ""));
        }
    }
    return list;
}

typedef struct writing
{
    char *text;
    size_t length;
    bool lines, notes; /* Items on lines of their own; comments among them. */
    bool plain;        /* Every item so, closed on the line it opens on or on one of its own. */
    int comments;
} writing;

static void add(writing *w, const char *text)
{
    const size_t length = strlen(text);
    CHECK(w->length + length < ROOM);
    memcpy(w->text + w->length, text, length + 1);
    w->length += length;
}

static void add_line(writing *w, int indent)
{
    add(w, "\n");
    while (indent--)
    {
        add(w, " ");
    }
}

static void add_note(writing *w)
{
    char note[16];
    (void)snprintf(note, sizeof(note), "-- n%d", w->comments++);
    add(w, note);
}

static void add_list(writing *w, tree *t, int list, int indent);

static void add_item(writing *w, tree *t, int item, int indent)
{
    part *const p = &t->at[item];
    const bool literal = p->literal && !w->plain;
    bool line = false; /* The last list there closed on a line of its own. */
    add(w, p->optioned ? "\\item(keep-with-next: true)" : "\\item");
    add(w, literal ? "[[" : "{");
    for (int i = p->first; i != NONE; i = t->at[i].next)
    {
        const part *const one = &t->at[i];
        const bool first = i == p->first;
        const bool after = !first && t->at[one->before].is == LIST;
        if (one->is == LIST)
        {
            if (w->notes && !draw(6))
            {
                add_line(w, indent + 2);
                add_note(w);
                add_line(w, indent + 2);
            }
            else if (w->plain || (w->lines ? !first || draw(3) : !first && draw(3)))
            {
                w->lines ? add_line(w, indent + 2) : add(w, " ");
            }
            add_list(w, t, i, indent + 2);
            line = w->lines;
            continue;
        }
        if (after && draw(2) && !line)
        {
            add(w, " ");
        }
        else if (!first)
        {
            add(w, after && draw(2) ? "" : "\n");
            add_line(w, indent + 2);
        }
        add(w, one->is == EMPTY ? "\\blankline" : one->name);
        line = false;
    }
    if (line && w->notes && !draw(6))
    {
        add_line(w, indent + 2);
        add_note(w);
        add_line(w, indent);
    }
    else if (w->plain ? p->first != p->last || line : line && draw(8))
    {
        add_line(w, indent);
    }
    add(w, literal ? "]]" : "}");
}

static void add_list(writing *w, tree *t, int list, int indent)
{
    const bool lines = w->lines;
    w->lines = w->plain || (lines && draw(12));
    bool noted = false;
    add(w, t->at[list].numbered ? "\\list(kind: numbered){" : "\\list{");
    for (int i = t->at[list].first; i != NONE; i = t->at[i].next)
    {
        noted = w->notes && !draw(8);
        if (noted)
        {
            add(w, " ");
            add_note(w);
        }
        if (w->notes && !draw(8))
        {
            add_line(w, indent + 2);
            add_note(w);
            noted = true;
        }
        if (w->lines || noted)
        {
            add_line(w, indent + 2);
        }
        add_item(w, t, i, indent + 2);
    }
    noted = w->notes && !draw(8);
    if (noted)
    {
        add(w, " ");
        add_note(w);
    }
    if (w->lines || noted)
    {
        add_line(w, indent);
    }
    add(w, "}");
    w->lines = lines;
}

/* A text as add_list writes one and as a step leaves it, read without the engine. */
typedef struct reading
{
    const char *at, *start;
    char *notes; /* The comments, in order. */
    bool wrong;  /* What stands there is no such text. */
} reading;

/* Past the blanks and comments, in code or in text: whether a blank line is among them. */
static bool read_blanks(reading *r, bool code)
{
    int endings = 0;
    bool parted = false;
    for (bool first = code || r->at[-1] == '\n';; ++r->at)
    {
        if (*r->at == '\n')
        {
            parted = parted || ++endings > 1;
            first = true;
        }
        else if (first && !strncmp(r->at, "-- n", 4))
        {
            const int length = (int)strcspn(r->at, "\n");
            r->notes += sprintf(r->notes, "%.*s ", length, r->at);
            r->at += length - 1;
            endings = 0;
        }
        else if (*r->at != ' ')
        {
            return parted;
        }
    }
}

static bool passed(reading *r, const char *text)
{
    const bool here = !strncmp(r->at, text, strlen(text));
    r->at += here ? strlen(text) : 0;
    return here;
}

static int read_list(reading *r, tree *t);

/* The parts of an item, up to its closer. A step that writes in a literal group closes it with a
 * brace: whoever makes the change opens it with one. */
static void read_item(reading *r, tree *t, int item)
{
    const bool literal = passed(r, "[[");
    r->wrong = r->wrong || !(literal || passed(r, "{"));
    t->at[item].place = (size_t)(r->at - r->start);
    bool parted = true;
    for (read_blanks(r, false); !r->wrong && !(literal && passed(r, "]]")) && !passed(r, "}");
         parted = read_blanks(r, false))
    {
        const int last = t->at[item].last;
        char name[16];
        if (passed(r, "\\list"))
        {
            put(t, item, last, read_list(r, t));
            continue;
        }
        /* Two texts are two paragraphs. */
        r->wrong = last != NONE && t->at[last].is != LIST && !parted;
        if (passed(r, "\\blankline"))
        {
            put(t, item, last, made(t, EMPTY, ""));
            continue;
        }
        const size_t length = strspn(r->at, "w0123456789");
        r->wrong = r->wrong || !length || length >= sizeof(name);
        (void)snprintf(name, sizeof(name), "%.*s", (int)length, r->at);
        r->at += length;
        put(t, item, last, made(t, WORDS, name));
    }
}

static int read_list(reading *r, tree *t)
{
    const int list = made(t, LIST, "");
    t->at[list].numbered = passed(r, "(kind: numbered)");
    r->wrong = r->wrong || !passed(r, "{");
    for (read_blanks(r, true); !r->wrong && !passed(r, "}"); read_blanks(r, true))
    {
        const int item = put(t, list, t->at[list].last, made(t, ITEM, ""));
        r->wrong = !passed(r, "\\item");
        t->at[item].optioned = passed(r, "(keep-with-next: true)");
        read_item(r, t, item);
    }
    return list;
}

/* What the page shows of a list, in order: markers, texts and empty paragraphs. */
static char *shown(const tree *t, int list, int level, char *out)
{
    for (int i = t->at[list].first; i != NONE; i = t->at[i].next)
    {
        const part *const item = &t->at[i];
        out += sprintf(out, "%d%c%s %s", level, t->at[list].numbered ? '#' : '*',
                       item->optioned ? "o" : "", item->first == NONE ? "- " : "");
        for (int k = item->first; k != NONE; k = t->at[k].next)
        {
            out = t->at[k].is == LIST
                      ? shown(t, k, level + 1, out)
                      : out + sprintf(out, "%s ", t->at[k].is == EMPTY ? "-" : t->at[k].name);
        }
    }
    *out = 0;
    return out;
}

/* An item that shows nothing gets the empty paragraph it stands for. */
static void filled(tree *t, int item)
{
    if (t->at[item].first == NONE)
    {
        put(t, item, NONE, made(t, EMPTY, ""));
    }
}

/* The item one level in, under the one before it. */
static void goes_in(tree *t, int item)
{
    const int list = t->at[item].up;
    const int above = t->at[item].before;
    int nested = t->at[above].last;
    if (nested == NONE || t->at[nested].is != LIST)
    {
        filled(t, above);
        nested = put(t, above, t->at[above].last, made(t, LIST, ""));
        t->at[nested].numbered = t->at[list].numbered;
    }
    put(t, nested, t->at[nested].last, cut(t, item));
}

/* The item one level out, behind the one its list is in. */
static void goes_out(tree *t, int item)
{
    part *const at = t->at;
    const int list = at[item].up;
    const int owner = at[list].up;
    const int rest = at[item].next;
    if (rest != NONE)
    {
        int nested = at[item].last;
        if (nested == NONE || at[nested].is != LIST || at[nested].numbered != at[list].numbered)
        {
            filled(t, item);
            nested = put(t, item, at[item].last, made(t, LIST, ""));
            at[nested].numbered = at[list].numbered;
        }
        moved(t, rest, nested);
    }
    if (at[list].next != NONE)
    {
        filled(t, item);
        moved(t, at[list].next, item);
    }
    cut(t, item);
    if (at[list].first == NONE)
    {
        cut(t, list);
    }
    put(t, at[owner].up, owner, item);
    if (at[owner].first == NONE && !at[owner].optioned)
    {
        cut(t, owner);
    }
}

static bool holds_item(const tree *t, int item, int in)
{
    while (item != NONE && item != in)
    {
        item = t->at[item].up;
    }
    return item == in;
}

/* How many lists deep `p` nests. */
static int deep(const tree *t, int p)
{
    int most = 0;
    for (int i = t->at[p].first; i != NONE; i = t->at[i].next)
    {
        const int held = deep(t, i);
        most = held > most ? held : most;
    }
    return most + (t->at[p].is == LIST);
}

/* The step as the tree takes it, one item after another; false where none moves. */
static bool step(tree *t, const int *items, int count, bool deeper)
{
    int moves[PLACES];
    int length = 0;
    int held = NONE;
    for (int i = 0; i < count; ++i)
    {
        const int item = items[i];
        if (held != NONE && holds_item(t, item, held))
        {
            continue;
        }
        const bool goes = deeper ? t->at[item].before != NONE : t->at[t->at[item].up].up != NONE;
        held = goes || deeper ? item : held;
        if (goes)
        {
            moves[length++] = item;
        }
    }
    for (int i = 0; i < length; ++i)
    {
        (deeper ? goes_in : goes_out)(t, moves[i]);
    }
    return length;
}

/* A step out behind a step in writes what stood there before. */
static void steps_back(const char *text, const char *in, marks m)
{
    static char back[ROOM];
    parsed d = parse(in);
    step_change change;
    CHECK(level(litryn_allocator_system(), &d, &m, false, false, &change) == LITRYN_OK &&
          !change.refusal);
    changed(in, &change, &m, back, sizeof(back));
    if (strcmp(back, text) != 0)
    {
        fprintf(stderr, "in and out:\n%s\nmade\n%s\nmade\n%s\n", text, in, back);
    }
    CHECK(!strcmp(back, text));
    litryn_source_change_destroy(&change.made);
    parsed_destroy(&d);
}

static void random_lists(void)
{
    static tree t;
    static tree before;
    static tree after;
    static char text[ROOM];
    static char then[ROOM];
    static char notes[2][ROOM];
    static char pages[2][ROOM];
    static const char head[] = "\\paginate(p){\n";
    static const char tail[] = "\n}\n";
    const int lists = test_size_reduced() ? 1200 : 12000;
    int moves = 0;
    int stays = 0;
    int backs = 0;
    for (int n = 0; n < lists; ++n)
    {
        int names = 0;
        t.count = before.count = after.count = 0;
        notes[0][0] = notes[1][0] = 0;
        const int root = drawn(&t, 0, &names, 1 + n * 200 / lists); /* The small ones first. */
        const bool plain = n % 4 == 0;
        writing w = {
            .text = text, .lines = plain || draw(6), .notes = !plain && !draw(3), .plain = plain};
        add(&w, head);
        add_list(&w, &t, root, 0);
        add(&w, tail);
        reading r = {
            .at = text + strlen(head) + strlen("\\list"), .start = text, .notes = notes[0]};
        const int top = read_list(&r, &before);
        shown(&t, root, 1, pages[0]);
        shown(&before, top, 1, pages[1]);
        CHECK(!r.wrong && !strcmp(pages[0], pages[1]) && !strcmp(r.at, tail));
        /* A few of its items, in the order of the text. */
        int items[PLACES];
        marks m = {.count = 0};
        for (int i = 0; i < before.count && m.count < PLACES; ++i)
        {
            if (before.at[i].is == ITEM && !draw(4))
            {
                items[m.count] = i;
                m.at[m.count++] = before.at[i].place;
            }
        }
        if (plain && m.count)
        {
            const int one = draw((int)m.count);
            items[0] = items[one];
            m = (marks){.at = {m.at[one]}, .count = 1};
        }
        const bool deeper = draw(2);
        if (!m.count || deep(&before, top) > 7)
        {
            continue;
        }
        parsed d = parse(text);
        step_change change;
        CHECK(level(litryn_allocator_system(), &d, &m, deeper, false, &change) == LITRYN_OK);
        changed(text, &change, &m, then, sizeof(then));
        const bool goes = step(&before, items, (int)m.count, deeper);
        r = (reading){
            .at = then + strlen(head) + strlen("\\list"), .start = then, .notes = notes[1]};
        const int now = read_list(&r, &after);
        shown(&before, top, 1, pages[0]);
        shown(&after, now, 1, pages[1]);
        const bool right = !r.wrong && goes == !change.refusal && !strcmp(pages[0], pages[1]) &&
                           !strcmp(notes[0], notes[1]) && !strcmp(r.at, tail);
        if (!right)
        {
            fprintf(stderr, "list %d, %s, refusal %d, items", n, deeper ? "in" : "out",
                    change.refusal);
            for (size_t i = 0; i < m.count; ++i)
            {
                const int first = before.at[items[i]].first;
                fprintf(stderr, " %s", first == NONE ? "-" : before.at[first].name);
            }
            fprintf(stderr, ":\n%s\nmade\n%s\nshows    %s\nexpected %s\n", text, then, pages[1],
                    pages[0]);
        }
        CHECK(right);
        moves += goes;
        stays += !goes;
        litryn_source_change_destroy(&change.made);
        parsed_destroy(&d);
        if (goes && deeper && plain)
        {
            steps_back(text, then, m);
            ++backs;
        }
    }
    printf("%d lists: %d steps move what the tree moves, %d move nothing, %d in and out\n", lists,
           moves, stays, backs);
    CHECK(moves > lists / 4 && stays && backs > lists / 50);
}

int main(void)
{
    steps_in();
    steps_out();
    random_lists();
    return EXIT_SUCCESS;
}
