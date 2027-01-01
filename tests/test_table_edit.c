/* What the table commands write (table_edit.h). In a text here `<` and `>` stand round what is
 * selected and `^` where the caret is, before a command and after it. */
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "table_edit.h"
#include "table_read.h"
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

static const litryn_source_id id = {94};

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

/* `text` without its marks, which `ends` are the places of. */
static void unmarked(const char *text, char *out, size_t room, size_t ends[2])
{
    size_t length = 0;
    ends[0] = ends[1] = 0;
    for (; *text; ++text)
    {
        CHECK(length + 1 < room);
        if (*text == '^' || *text == '<')
        {
            ends[0] = length;
        }
        if (*text == '^' || *text == '>')
        {
            ends[1] = length;
        }
        if (*text != '^' && *text != '<' && *text != '>')
        {
            out[length++] = *text;
        }
    }
    out[length] = 0;
}

/* `text` with the marks of [start, start + length). */
static void marked(const char *text, size_t start, size_t length, char *out, size_t room)
{
    const size_t whole = strlen(text);
    CHECK(start + length <= whole && whole + 3 < room);
    memcpy(out, text, start);
    out += start;
    *out++ = length ? '<' : '^';
    memcpy(out, text + start, length);
    out += length;
    if (length)
    {
        *out++ = '>';
    }
    memcpy(out, text + start + length, whole - start - length + 1);
}

static litryn_result edit(litryn_allocator a, const parsed *d, const size_t ends[2],
                          litryn_table_operation operation, bool compact, litryn_table_change *out)
{
    return litryn_table_edit(a, d->source, id, 1, d->syntax, d->authored, ends[0], ends[1],
                             operation, NULL, compact, out);
}

/* `text` as the change leaves it. */
static void changed(const char *text, const litryn_table_change *change, char *out, size_t room)
{
    const litryn_source_edit *const edits = change->made.edits.data;
    size_t at = 0;
    size_t length = 0;
    for (size_t i = 0; i <= change->made.edits.length; ++i)
    {
        const bool last = i == change->made.edits.length;
        const size_t to = last ? strlen(text) : edits[i].start;
        const size_t writes = last ? 0 : edits[i].insert_length;
        CHECK(to >= at && (!i || last || to > edits[i - 1].start) &&
              length + (to - at) + writes < room);
        memcpy(out + length, text + at, to - at);
        length += to - at;
        if (writes)
        {
            memcpy(out + length, edits[i].insert, writes);
        }
        length += writes;
        at = last ? to : to + edits[i].delete_length;
    }
    out[length] = 0;
}

typedef struct table_case
{
    litryn_table_operation operation;
    const char *before;
    const char *after; /* NULL where it refuses, */
    litryn_table_refusal refusal;
    bool compact;
} table_case;

/* One case, and that a refused allocation at any place refuses all of it. */
static bool case_stands(const table_case *c)
{
    const litryn_allocator a = litryn_allocator_system();
    char text[2048];
    char after[2048];
    char shown[2048];
    size_t ends[2];
    unmarked(c->before, text, sizeof(text), ends);
    parsed d = parse(text);
    litryn_table_change change;
    CHECK(edit(a, &d, ends, c->operation, c->compact, &change) == LITRYN_OK);
    bool stands = change.refusal == c->refusal && (c->after || !change.made.edits.length);
    if (stands && c->after)
    {
        changed(text, &change, after, sizeof(after));
        marked(after, change.start, change.length, shown, sizeof(shown));
        stands = !strcmp(shown, c->after);
        if (!stands)
        {
            fprintf(stderr, "operation %d\nof       %s\nmade     %s\nexpected %s\n", c->operation,
                    c->before, shown, c->after);
        }
    }
    else if (!stands)
    {
        fprintf(stderr, "operation %d refused with %d, expected %d: %s\n", c->operation,
                change.refusal, c->refusal, c->before);
    }
    litryn_table_change_destroy(&change);
    test_allocator_state memory = {0};
    CHECK(edit(test_allocator_make(&memory), &d, ends, c->operation, c->compact, &change) ==
          LITRYN_OK);
    litryn_table_change_destroy(&change);
    const size_t sites = memory.attempts;
    CHECK(!memory.live_count);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        CHECK(edit(test_allocator_make(&memory), &d, ends, c->operation, c->compact, &change) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !change.made.edits.length);
        litryn_table_change_destroy(&change);
        CHECK(!memory.live_count);
    }
    parsed_destroy(&d);
    return stands;
}

static void cases_stand(const table_case *cases, size_t count, const char *what)
{
    size_t failed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        failed += !case_stands(&cases[i]);
    }
    CHECK(!failed);
    printf("PASS %zu %s\n", count, what);
}

#define COUNT(x) (sizeof(x) / sizeof((x)[0]))
#define OPEN "\\paginate(p){\\table{\n  "
#define CLOSE "}}\n"

static void joins(void)
{
    static const table_case cases[] = {
        /* Across a row, down a column, and over two of each; the rest of each row kept. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb> | Cc}\n  \\row{Dd | Ee | Ff}\n  \\row{Gg | Hh | Ii}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\nBb} | Cc}\n  \\row{Dd | Ee | Ff}\n  "
                       "\\row{Gg | Hh | Ii}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb | Cc}\n  \\row{Dd> | Ee | Ff}\n  \\row{Gg | Hh | Ii}" CLOSE,
         .after = OPEN "\\row{\\cell(row-span: 2){^Aa\n\nDd} | Bb | Cc}\n  \\row{Ee | Ff}\n  "
                       "\\row{Gg | Hh | Ii}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa | Bb | Cc}\n  \\row{Dd | <Ee | Ff}\n  \\row{Gg | Hh | Ii>}" CLOSE,
         .compact = true,
         .after = OPEN "\\row{Aa | Bb | Cc}\n  \\row{Dd | \\cell(span:2,row-span:2){^Ee\n\nFf\n\n"
                       "Hh\n\nIi}}\n  \\row{Gg}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb | Cc}\n  \\row{Dd | Ee> | Ff}\n  \\row{Gg | Hh | Ii}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2, row-span: 2){^Aa\n\nBb\n\nDd\n\nEe} | Cc}\n  "
                       "\\row{Ff}\n  \\row{Gg | Hh | Ii}" CLOSE},
        /* A written cell keeps its options and takes the spans in its list's spacing (a new
         * list as the format setting writes one); an empty cell adds nothing. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell(fill: sand){<Aa} |> | Cc}\n  \\row{Dd | Ee | Ff}" CLOSE,
         .after = OPEN "\\row{\\cell(fill: sand, span: 2){^Aa} | Cc}\n  \\row{Dd | Ee | Ff}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell{<} | Bb>}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Bb}}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell{<} | Bb>}\n  \\row{Dd | Ee}" CLOSE,
         .compact = true,
         .after = OPEN "\\row{\\cell(span:2){^Bb}}\n  \\row{Dd | Ee}" CLOSE},
        /* An empty bare cell the others' texts go to. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{< | Bb>}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Bb}}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa |<}\n  \\row{Dd | Ee>}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(row-span: 2){^Ee}}\n  \\row{Dd}" CLOSE},
        /* A cell spanning into the rectangle widens it. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa | <Bb | Cc}\n  \\row{\\cell(span: 2){Dd>} | Ff}\n  \\row{Gg | Hh "
                        "| Ii}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2, row-span: 2){^Aa\n\nBb\n\nDd} | Cc}\n  \\row{Ff}\n  "
                       "\\row{Gg | Hh | Ii}" CLOSE},
        /* A spanning cell joined takes the rectangle's spans in place of its own. */
        {.operation = LITRYN_TABLE_JOIN,
         .before =
             OPEN "\\row{\\cell(row-span: 2){<Aa} | Bb}\n  \\row{Ee}\n  \\row{Gg> | Hh}" CLOSE,
         .after =
             OPEN "\\row{\\cell(row-span: 3){^Aa\n\nGg} | Bb}\n  \\row{Ee}\n  \\row{Hh}" CLOSE},
        /* Every cell of a row joined with the one above: no row is left of it, nor of the header
         * rows it was one of. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb}\n  \\row{Dd | Ee>}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\nBb\n\nDd\n\nEe}}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = "\\paginate(p){\\table(header-rows: 2, footer-rows: 1){\n  \\row{<Aa}\n  "
                   "\\row{Dd>}\n  \\row{Gg}\n  \\row{Hh}}}\n",
         .after = "\\paginate(p){\\table(header-rows: 1, footer-rows: 1){\n  "
                  "\\row{\\cell{^Aa\n\nDd}}\n  \\row{Gg}\n  \\row{Hh}}}\n"},
        /* Lines ending CR LF are joined with them. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = "\\paginate(p){\\table{\r\n\\row{<Aa | Bb>}\r\n\\row{Dd | Ee}}}\r\n",
         .after = "\\paginate(p){\\table{\r\n\\row{\\cell(span: 2){^Aa\r\n\r\nBb}}\r\n\\row{Dd | "
                  "Ee}}}\r\n"},
        /* What comments say of the cells that go stays, on lines of its own. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb>\n  -- note\n}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\nBb}\n  -- note\n}\n  \\row{Dd | Ee}" CLOSE},
        /* A literal cell's text as it reads in braces. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | \\cell[[b | {b}]]>}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\nb | \\{b\\}}}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell[[<a | {a}]] | Bb>}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^a | \\{a\\}\n\nBb}}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row[[<a | {a}]]\n  \\row{Dd>}\n  \\row{Gg}" CLOSE,
         .after = OPEN "\\row{\\cell{^a | \\{a\\}\n\nDd}}\n  \\row{Gg}" CLOSE},
        /* Two hyphens that come to stand first on a line are text there too. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | -- so>}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\n\\-- so}}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | \\cell[[\n-- so\n-- on]]>}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\n\\-- so\n\\-- on}}\n  \\row{Dd | "
                       "Ee}" CLOSE},
        /* A problem in a cell that goes, or in another's text, is none of the table's. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<\\nosuch{Aa} | Bb>}\n  \\row{\\nosuch{Dd} | Ee}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^\\nosuch{Aa}\n\nBb}}\n  \\row{\\nosuch{Dd} | "
                       "Ee}" CLOSE},
        /* One cell; places outside the table or in two; a span that is no number; text beside a
         * written cell; rows of different widths. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{A^a | Bb}\n  \\row{Dd | Ee}" CLOSE,
         .refusal = LITRYN_TABLE_ONE_CELL},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa | Bb | Cc}\n  \\row{\\cell(span: 2){<Dd>} | Ff}" CLOSE,
         .refusal = LITRYN_TABLE_ONE_CELL},
        {.operation = LITRYN_TABLE_JOIN,
         .before = "<Before " OPEN "\\row{Aa> | Bb}" CLOSE,
         .refusal = LITRYN_TABLE_NO_CELL},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb}}\n\\table{\\row{Cc> | Dd}" CLOSE,
         .refusal = LITRYN_TABLE_NO_CELL},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell(span: 1 + 1){Aa} | <Bb}\n  \\row{Dd | Ee | Ff>}" CLOSE,
         .refusal = LITRYN_TABLE_NUMBER},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{x \\cell{<Aa} | Bb>}\n  \\row{Dd | Ee}" CLOSE,
         .refusal = LITRYN_TABLE_PROBLEM},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{<Aa | Bb>}\n  \\row{Dd | Ee | Ff}" CLOSE,
         .refusal = LITRYN_TABLE_PROBLEM},
        /* A header row with one below it, a footer row with one above: neither is both. */
        {.operation = LITRYN_TABLE_JOIN,
         .before = "\\paginate{\\table(header-rows: 1){\\row{<Aa | Bb}\\row{Dd> | Ee}}}",
         .refusal = LITRYN_TABLE_ACROSS},
        {.operation = LITRYN_TABLE_JOIN,
         .before = "\\paginate{\\table(footer-rows: 1){\\row{<Aa | Bb}\\row{Dd> | Ee}}}",
         .refusal = LITRYN_TABLE_ACROSS},
        {.operation = LITRYN_TABLE_JOIN,
         .before = "\\paginate{\\table(header-rows: 1){\\row{<Aa | Bb}\\row{Dd | Ee>}}}",
         .after = "\\paginate{\\table(header-rows: 1){\\row{\\cell(span: 2){^Aa\n\nBb\n\nDd\n\nEe}}"
                  "}}"},
    };
    cases_stand(cases, COUNT(cases),
                "cells joined across rows and columns: spans written, what they hold in order, "
                "rows, options and comments kept");
}

static void rows(void)
{
    static const table_case cases[] = {
        /* A row on a line of its own, indented as its neighbour; rows on one line; the last. */
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{D^d | Ee}\n" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{\\cell{^} | \\cell{}}\n  \\row{Dd | Ee}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "\\row{Aa | B^b}\n  \\row{Dd | Ee}\n" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{\\cell{^} | \\cell{}}\n  \\row{Dd | Ee}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = OPEN "\\row{A^a | Bb}\n  \\row{Dd | Ee}\n" CLOSE,
         .after = OPEN "\\row{\\cell{^} | \\cell{}}\n  \\row{Aa | Bb}\n  \\row{Dd | Ee}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{Dd | E^e}\n" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee}\n  \\row{\\cell{^} | \\cell{}}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\\table{\\row{A^a | Bb}\\row{Dd | Ee}}}",
         .after = "\\paginate{\\table{\\row{Aa | Bb}\\row{\\cell{^} | \\cell{}}\\row{Dd | Ee}}}"},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\\table{\\row{A^a | Bb}}}",
         .after = "\\paginate{\\table{\\row{Aa | Bb}\\row{\\cell{^} | \\cell{}}}}"},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\n  \\table{\n    \\row{A^a | Bb}\n  }\n}\n",
         .after = "\\paginate{\n  \\table{\n    \\row{Aa | Bb}\n    \\row{\\cell{^} | \\cell{}}\n"
                  "  }\n}\n"},
        /* As many as the selection covers, either way round. */
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = OPEN "\\row{<Aa | Bb}\n  \\row{Dd> | Ee}\n" CLOSE,
         .after = OPEN "\\row{\\cell{^} | \\cell{}}\n  \\row{\\cell{} | \\cell{}}\n  \\row{Aa | Bb}"
                       "\n  \\row{Dd | Ee}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "\\row{<Aa | Bb}\n  \\row{Dd> | Ee}\n" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee}\n  \\row{\\cell{^} | \\cell{}}\n  "
                       "\\row{\\cell{} | \\cell{}}\n" CLOSE},
        /* A cell that spans over the place takes the new row too, and no cell stands there. */
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "\\row{\\cell(row-span: 2){Aa} | B^b}\n  \\row{Ee}\n" CLOSE,
         .after =
             OPEN "\\row{\\cell(row-span: 3){Aa} | Bb}\n  \\row{\\cell{^}}\n  \\row{Ee}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "\\row{\\cell(row-span: 2){A^a} | Bb}\n  \\row{Ee}\n" CLOSE,
         .after = OPEN "\\row{\\cell(row-span: 2){Aa} | Bb}\n  \\row{Ee}\n  \\row{\\cell{^} | "
                       "\\cell{}}\n" CLOSE},
        /* Rows among the header's or the footer's are of them; beside them they are not. */
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = "\\paginate{\\table(header-rows: 1){\n\\row{A^a}\n\\row{Bb}}}",
         .after = "\\paginate{\\table(header-rows: 2){\n\\row{\\cell{^}}\n\\row{Aa}\n\\row{Bb}}}"},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\\table(header-rows: 1){\n\\row{A^a}\n\\row{Bb}}}",
         .after = "\\paginate{\\table(header-rows: 1){\n\\row{Aa}\n\\row{\\cell{^}}\n\\row{Bb}}}"},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\\table(footer-rows: 1){\n\\row{Aa}\n\\row{B^b}}}",
         .after = "\\paginate{\\table(footer-rows: 2){\n\\row{Aa}\n\\row{Bb}\n\\row{\\cell{^}}}}"},
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = "\\paginate{\\table(footer-rows: 1){\n\\row{Aa}\n\\row{B^b}}}",
         .after = "\\paginate{\\table(footer-rows: 1){\n\\row{Aa}\n\\row{\\cell{^}}\n\\row{Bb}}}"},
        /* A comment above a row, or behind it, stays with it. */
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = OPEN "\\row{Aa}\n  -- of the second\n  \\row{B^b}" CLOSE,
         .after = OPEN "\\row{Aa}\n  \\row{\\cell{^}}\n  -- of the second\n  \\row{Bb}" CLOSE},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "\\row{A^a} -- of the first\n  \\row{Bb}" CLOSE,
         .after = OPEN "\\row{Aa} -- of the first\n  \\row{\\cell{^}}\n  \\row{Bb}" CLOSE},
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = OPEN "\\row{Aa} -- of the first\n  \\row{B^b}" CLOSE,
         .after = OPEN "\\row{Aa} -- of the first\n  \\row{\\cell{^}}\n  \\row{Bb}" CLOSE},
        /* Lines ending CR LF. */
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\\table{\r\n\\row{A^a}\r\n\\row{Bb}}}",
         .after = "\\paginate{\\table{\r\n\\row{Aa}\r\n\\row{\\cell{^}}\r\n\\row{Bb}}}"},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate{\\table{\r\n\\row{A^a} -- note\r\n}}",
         .after = "\\paginate{\\table{\r\n\\row{Aa} -- note\r\n\\row{\\cell{^}}\r\n}}"},

        /* Out: with its line, or from the middle of one; the caret where the next one stands. */
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{Dd | E^e}\n  \\row{Gg | Hh}\n" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{Gg | ^Hh}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{A^a | Bb}\n  \\row{Dd | Ee}\n" CLOSE,
         .after = OPEN "\\row{^Dd | Ee}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee^}\n" CLOSE,
         .after = OPEN "\\row{Aa | ^Bb}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = "\\paginate{\\table{\\row{Aa}\\row{B^b}\\row{Cc}}}",
         .after = "\\paginate{\\table{\\row{Aa}\\row{^Cc}}}"},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = "\\paginate{\\table{\\row{Aa} \\row{B^b} \\row{Cc}}}",
         .after = "\\paginate{\\table{\\row{Aa} \\row{^Cc}}}"},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa}\n  \\row{<Bb}\n  \\row{Cc>}\n  \\row{Dd}\n" CLOSE,
         .after = OPEN "\\row{Aa}\n  \\row{^Dd}\n" CLOSE},
        /* A cell that goes on below stands in the next row then; one from above ends sooner. */
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa | \\cell(row-span: 2, fill: sand){Bb} | C^c}\n  \\row{Dd | Ff}"
                        "\n  \\row{Gg | Hh | Ii}\n" CLOSE,
         .after = OPEN "\\row{Dd | \\cell(fill: sand){Bb} | ^Ff}\n  \\row{Gg | Hh | Ii}\n" CLOSE},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa | \\cell(row-span: 3){Bb}}\n  \\row{D^d}\n  \\row{Gg}\n" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(row-span: 2){Bb}}\n  \\row{^Gg}\n" CLOSE},
        /* Of the header's rows; the last one of them. */
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = "\\paginate{\\table(header-rows: 2){\n\\row{A^a}\n\\row{Bb}\n\\row{Cc}}}",
         .after = "\\paginate{\\table(header-rows: 1){\n\\row{^Bb}\n\\row{Cc}}}"},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = "\\paginate{\\table(header-rows: 1){\n\\row{A^a}\n\\row{Bb}}}",
         .after = "\\paginate{\\table{\n\\row{^Bb}}}"},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = "\\paginate{\\table(align: center, footer-rows: 1){\n\\row{Aa}\n\\row{B^b}}}",
         .after = "\\paginate{\\table(align: center){\n\\row{^Aa}}}"},
        /* Comments between the rows stay where they are, one behind a row that goes too. */
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa}\n  -- of the second\n  \\row{B^b}\n  \\row{Cc}" CLOSE,
         .after = OPEN "\\row{Aa}\n  -- of the second\n  \\row{^Cc}" CLOSE},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa}\n  \\row{B^b} -- of the second\n  \\row{Cc}" CLOSE,
         .after = OPEN "\\row{Aa}\n  -- of the second\n  \\row{^Cc}" CLOSE},
        /* The only row, or all of them; a place in no cell. */
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{A^a | Bb}" CLOSE,
         .refusal = LITRYN_TABLE_LAST_ROW},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{<Aa}\n  \\row{Bb>}" CLOSE,
         .refusal = LITRYN_TABLE_LAST_ROW},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = OPEN "^\\row{Aa | Bb}" CLOSE,
         .refusal = LITRYN_TABLE_NO_CELL},
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate(p){No table^}",
         .refusal = LITRYN_TABLE_NO_CELL},
        /* Counts that are no numbers: where they are to change, and only there. */
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = "\\paginate{\\table(header-rows: 1 + 1){\\row{A^a}\\row{Bb}\\row{Cc}}}",
         .refusal = LITRYN_TABLE_NUMBER},
        {.operation = LITRYN_TABLE_ROW_ABOVE,
         .before = "\\paginate{\\table{\\row{\\cell(span: two){A^a}}\\row{Bb}}}",
         .refusal = LITRYN_TABLE_NUMBER},
        /* A table that is not closed. */
        {.operation = LITRYN_TABLE_ROW_BELOW,
         .before = "\\paginate(p){\\table{\\row{A^a",
         .refusal = LITRYN_TABLE_PROBLEM},
    };
    cases_stand(cases, COUNT(cases),
                "rows put in and taken out: lines, spans, header and footer counts, comments");
}

static void columns(void)
{
    static const table_case cases[] = {
        /* Before and after, parted as its neighbours are. */
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = OPEN "\\row{Aa | B^b}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell{^} | Bb}\n  \\row{Dd | \\cell{} | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee^}" CLOSE,
         .after = OPEN "\\row{Aa | Bb | \\cell{}}\n  \\row{Dd | Ee | \\cell{^}}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = OPEN "\\row{A^a|Bb}\n  \\row{Dd|Ee}" CLOSE,
         .after = OPEN "\\row{\\cell{^}|Aa|Bb}\n  \\row{\\cell{}|Dd|Ee}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = OPEN "\\row{A^a}\n  \\row{Dd}" CLOSE,
         .after = OPEN "\\row{\\cell{^} | Aa}\n  \\row{\\cell{} | Dd}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{<Aa | Bb> | Cc}" CLOSE,
         .after = OPEN "\\row{Aa | Bb | \\cell{^} | \\cell{} | Cc}" CLOSE},
        /* Cells on lines of their own, the bar at a line's end or first on it. */
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table{\n\\row{\n  A^a |\n  Bb\n}}}",
         .after = "\\paginate{\\table{\n\\row{\n  Aa |\n  \\cell{^} |\n  Bb\n}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table{\n\\row{\n  Aa |\n  B^b\n}}}",
         .after = "\\paginate{\\table{\n\\row{\n  Aa |\n  Bb |\n  \\cell{^}\n}}}"},
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = "\\paginate{\\table{\n\\row{Aa\n  | B^b\n}}}",
         .after = "\\paginate{\\table{\n\\row{Aa\n  | \\cell{^}\n  | Bb\n}}}"},
        /* Beside empty cells. */
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{A^a | Bb}\n  \\row{ | Ee}\n  \\row{|Hh}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell{^} | Bb}\n  \\row{ | \\cell{} | Ee}\n  "
                       "\\row{|\\cell{} | Hh}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{Aa | B^b}\n  \\row{Dd | }\n  \\row{Gg |}" CLOSE,
         .after = OPEN "\\row{Aa | Bb | \\cell{^}}\n  \\row{Dd | | \\cell{}}\n  "
                       "\\row{Gg | | \\cell{}}" CLOSE},
        /* A cell that spans over the place takes the new column too. */
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{\\cell(span: 2){Aa} | Cc}\n  \\row{D^d | Ee | Ff}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 3){Aa} | Cc}\n  \\row{Dd | \\cell{^} | Ee | Ff}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = OPEN "\\row{\\cell(span: 2, row-span: 2){Aa} | Cc}\n  \\row{Ff}\n  "
                        "\\row{Gg | H^h | Ii}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 3, row-span: 2){Aa} | Cc}\n  \\row{Ff}\n  "
                       "\\row{Gg | \\cell{^} | Hh | Ii}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{\\cell(row-span: 2){A^a} | Bb}\n  \\row{Ee}" CLOSE,
         .after =
             OPEN "\\row{\\cell(row-span: 2){Aa} | \\cell{^} | Bb}\n  \\row{\\cell{} | Ee}" CLOSE},
        /* A row of a literal group is one cell. */
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row[[a | b]]\n  \\row{D^d}" CLOSE,
         .after = OPEN "\\row{\\cell[[a | b]] | \\cell{}}\n  \\row{Dd | \\cell{^}}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = OPEN "\\row[=[^a | b]=]\n  \\row{Dd}" CLOSE,
         .after = OPEN "\\row{\\cell{^} | \\cell[=[a | b]=]}\n  \\row{\\cell{} | Dd}" CLOSE},
        /* Widths: that of the column it is put beside; one alone; a list on lines. */
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{Aa | B^b | Cc}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 2fr, 2fr, 3fr]){\\row{Aa | Bb | "
                  "\\cell{^} | Cc}}}"},
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = "\\paginate{\\table(column-widths:[1fr,2fr]){\\row{A^a | Bb}}}",
         .after = "\\paginate{\\table(column-widths:[1fr,1fr,2fr]){\\row{\\cell{^} | Aa | Bb}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: 2in, align: center){\\row{A^a}}}",
         .after = "\\paginate{\\table(column-widths: 2in, align: center){\\row{Aa | "
                  "\\cell{^}}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: [\n  1fr, -- first\n  2fr\n]){\\row{A^a | "
                   "Bb}}}",
         .after = "\\paginate{\\table(column-widths: [\n  1fr, -- first\n  1fr, 2fr\n]){\\row{Aa | "
                  "\\cell{^} | Bb}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{<Aa | Bb> | Cc}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 2fr, 1fr, 2fr, 3fr]){\\row{Aa | Bb | "
                  "\\cell{^} | \\cell{} | Cc}}}"},
        /* A comment above a cell stays above it. */
        {.operation = LITRYN_TABLE_COLUMN_BEFORE,
         .before = "\\paginate{\\table{\\row{\n-- grouping\n\\cell{A^a} | Bb}}}",
         .after = "\\paginate{\\table{\\row{\n\\cell{^} |\n-- grouping\n\\cell{Aa} | Bb}}}"},

        /* Out: a cell with a bar beside it; the caret where the next one stands. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{Aa | B^b | Cc}\n  \\row{Dd | Ee | Ff}" CLOSE,
         .after = OPEN "\\row{Aa | ^Cc}\n  \\row{Dd | Ff}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{A^a | Bb}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{^Bb}\n  \\row{Ee}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{Dd | E^e}" CLOSE,
         .after = OPEN "\\row{Aa}\n  \\row{^Dd}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{Aa | <Bb | Cc>}\n  \\row{Dd | Ee | Ff}" CLOSE,
         .after = OPEN "\\row{^Aa}\n  \\row{Dd}" CLOSE},
        /* Empty cells beside it stay empty, and one that goes takes a bar with it. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{Aa | B^b | Cc}\n  \\row{ | | Ff}\n  \\row{Gg | Hh | }" CLOSE,
         .after = OPEN "\\row{Aa | ^Cc}\n  \\row{ | Ff}\n  \\row{Gg | }" CLOSE},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{A^a | Bb}\n  \\row{ | Ee}\n  \\row{Gg | }" CLOSE,
         .after = OPEN "\\row{^Bb}\n  \\row{Ee}\n  \\row{ }" CLOSE},
        /* One that spans over it narrows; a row left without a cell of its own goes. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{\\cell(span: 3){Aa}}\n  \\row{Dd | E^e | Ff}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){Aa}}\n  \\row{Dd | ^Ff}" CLOSE},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{\\cell(row-span: 2){Aa} | Bb}\n  \\row{E^e}\n  \\row{Gg | Hh}" CLOSE,
         .after = OPEN "\\row{\\cell{Aa}}\n  \\row{^Gg}" CLOSE},
        /* Widths, their comments kept. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{Aa | B^b | Cc}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 3fr]){\\row{Aa | ^Cc}}}"},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table(column-widths: [\n  1fr, -- first\n  2fr, -- second\n  3fr\n"
                   "]){\\row{Aa | B^b | Cc}}}",
         .after = "\\paginate{\\table(column-widths: [\n  1fr, -- first\n  -- second\n  3fr\n"
                  "]){\\row{Aa | ^Cc}}}"},
        /* Alignments go and come with their columns, beside the widths; one alone is every
         * column's. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table(column-align: [start, center, end], column-widths: [1fr, "
                   "2fr, 3fr]){\\row{Aa | B^b | Cc}}}",
         .after = "\\paginate{\\table(column-align: [start, end], column-widths: [1fr, 3fr]){\\row{"
                  "Aa | ^Cc}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-align: [start, end]){\\row{Aa | B^b}}}",
         .after =
             "\\paginate{\\table(column-align: [start, end, end]){\\row{Aa | Bb | \\cell{^}}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-align: end){\\row{Aa | B^b}}}",
         .after = "\\paginate{\\table(column-align: end){\\row{Aa | Bb | \\cell{^}}}}"},
        /* Not one width a column: the list is another problem, and stays. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{Aa | B^b}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{^Aa}}}"},
        /* Comments of the cells that go stay. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{\n  Aa |\n  -- second\n  B^b |\n  Cc\n}}}",
         .after = "\\paginate{\\table{\\row{\n  Aa |\n  -- second\n  ^Cc\n}}}"},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{\n  Aa |\n  -- second\n  B^b\n}}}",
         .after = "\\paginate{\\table{\\row{\n  ^Aa\n  -- second\n}}}"},

        /* The review of the browser's own reading: comments above a cell and literal rows. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{\\cell(span: 2){First two} | WO^RD}\\row{A | B | C}}}",
         .after = "\\paginate{\\table{\\row{\\cell(span: 2){^First two}}\\row{A | B}}}"},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{\n-- grouping\n\\cell(span: 2){First two} | WO^RD}"
                   "\\row{A | B | C}}}",
         .after = "\\paginate{\\table{\\row{\n-- grouping\n\\cell(span: 2){^First two}}"
                  "\\row{A | B}}}"},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{A | WO^RD | C}\\row{\n-- grouping\n\\cell(span: 2)"
                   "{First two} | D}}}",
         .after = "\\paginate{\\table{\\row{A | ^C}\\row{\n-- grouping\n\\cell{First two} | D}}}"},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{A | B | WO^RD}\\row{\n-- grouping\n\\cell(span: 2)"
                   "{First two} | C}}}",
         .after = "\\paginate{\\table{\\row{A | ^B}\\row{\n-- grouping\n\\cell(span: 2){First two}"
                  "}}}"},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table(column-widths: [1fr]){\\row[=[A | WO^RD | C]=]"
                   "\\row[[D | E | F]]}}",
         .refusal = LITRYN_TABLE_LAST_COLUMN},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table{\\row{A \\| WO^RD \\| C}\\row{D \\| E \\| F}}}",
         .refusal = LITRYN_TABLE_LAST_COLUMN},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{\\cell(span: 2)"
                   "{First two} | WO^RD}\\row{A | B | C}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr, 3fr]){\\row{\\cell(span: 2)"
                  "{First two} | WORD | \\cell{^}}\\row{A | B | C | \\cell{}}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{\n-- grouping\n"
                   "\\cell(span: 2){First two} | WO^RD}\\row{A | B | C}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr, 3fr]){\\row{\n-- grouping\n"
                  "\\cell(span: 2){First two} | WORD | \\cell{^}}\\row{A | B | C | \\cell{}}}}"},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr]){\\row{A | B | WO^RD}\\row{\n"
                   "-- grouping\n\\cell(span: 2){First two} | D}}}",
         .after = "\\paginate{\\table(column-widths: [1fr, 2fr, 3fr, 3fr]){\\row{A | B | WORD | "
                  "\\cell{^}}\\row{\n-- grouping\n\\cell(span: 2){First two} | D | \\cell{}}}}"},

        /* The only column; widths written elsewhere; text beside a cell. */
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = OPEN "\\row{A^a}\n  \\row{Dd}" CLOSE,
         .refusal = LITRYN_TABLE_LAST_COLUMN},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = "\\paginate{\\table(column-widths: widths){\\row{A^a | Bb}}}",
         .refusal = LITRYN_TABLE_COLUMNS},
        {.operation = LITRYN_TABLE_COLUMNS_OUT,
         .before = "\\paginate{\\table(column-align: sides){\\row{A^a | Bb}}}",
         .refusal = LITRYN_TABLE_COLUMNS},
        {.operation = LITRYN_TABLE_COLUMN_AFTER,
         .before = OPEN "\\row{x \\cell{A^a} | Bb}" CLOSE,
         .refusal = LITRYN_TABLE_PROBLEM},
    };
    cases_stand(cases, COUNT(cases),
                "columns put in and taken out: bars, spans, widths, comments, literal rows");
}

static void others(void)
{
    static const table_case cases[] = {
        /* The first row, or as many as a cell of it spans; off again. */
        {.operation = LITRYN_TABLE_HEADER,
         .before = OPEN "\\row{Aa}\n  \\row{<Bb>}" CLOSE,
         .after = "\\paginate(p){\\table(header-rows: 1){\n  \\row{Aa}\n  \\row{<Bb>}" CLOSE},
        {.operation = LITRYN_TABLE_HEADER,
         .before = OPEN "\\row{\\cell(row-span: 2){Aa} | Bb}\n  \\row{\\cell(row-span: 2){D^d}}\n  "
                        "\\row{Ee}\n  \\row{Gg | Hh}" CLOSE,
         .after = "\\paginate(p){\\table(header-rows: 3){\n  \\row{\\cell(row-span: 2){Aa} | Bb}\n"
                  "  \\row{\\cell(row-span: 2){D^d}}\n  \\row{Ee}\n  \\row{Gg | Hh}" CLOSE},
        {.operation = LITRYN_TABLE_HEADER,
         .before = "\\paginate{\\table(header-rows: 2, align: center){\\row{Aa}\\row{B^b}}}",
         .after = "\\paginate{\\table(align: center){\\row{Aa}\\row{B^b}}}"},
        {.operation = LITRYN_TABLE_HEADER,
         .before = "\\paginate{\\table(header-rows: 0){\\row{Aa}\\row{B^b}}}",
         .after = "\\paginate{\\table(header-rows: 1){\\row{Aa}\\row{B^b}}}"},
        /* Of footer rows alone. */
        {.operation = LITRYN_TABLE_HEADER,
         .before = "\\paginate{\\table(footer-rows: 2){\\row{Aa}\\row{B^b}}}",
         .after = "\\paginate{\\table(footer-rows: 1, header-rows: 1){\\row{Aa}\\row{B^b}}}"},
        {.operation = LITRYN_TABLE_HEADER,
         .before = "\\paginate{\\table(footer-rows: 1){\\row{A^a}}}",
         .after = "\\paginate{\\table(header-rows: 1){\\row{A^a}}}"},
        /* Whole in a column, as its own option says: an option that says what stands without one
         * goes. */
        {.operation = LITRYN_TABLE_WHOLE,
         .before = OPEN "\\row{Aa}\n  \\row{<Bb>}" CLOSE,
         .after = "\\paginate(p){\\table(keep-together: false){\n  \\row{Aa}\n  \\row{<Bb>}" CLOSE},
        {.operation = LITRYN_TABLE_WHOLE,
         .before = "\\paginate{\\table(header-rows: 1, keep-together: false){\\row{Aa}\\row{B^b}}}",
         .after = "\\paginate{\\table(header-rows: 1){\\row{Aa}\\row{B^b}}}"},
        {.operation = LITRYN_TABLE_WHOLE,
         .before = "\\paginate{\\table(keep-together: true){\\row{A^a}}}",
         .after = "\\paginate{\\table(keep-together: false){\\row{A^a}}}"},
        /* From anywhere between its braces. */
        {.operation = LITRYN_TABLE_HEADER,
         .before = OPEN "\\row{Aa}\n^\n" CLOSE,
         .after = "\\paginate(p){\\table(header-rows: 1){\n  \\row{Aa}\n^\n" CLOSE},

        /* The next cell's text, through the rows, and a new row past the last; the one before. */
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{A^a | \\cell(fill: sand){B b}}\n  \\row{Dd | Ee}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(fill: sand){<B b>}}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{Aa | <Bb>}\n  \\row{\\cell{} | Ee}" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{\\cell{^} | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{Dd | E^e}" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee}\n  \\row{\\cell{^} | \\cell{}}" CLOSE},
        {.operation = LITRYN_TABLE_PREVIOUS,
         .before = OPEN "\\row{Aa | Bb}\n  \\row{<Dd> | Ee}" CLOSE,
         .after = OPEN "\\row{Aa | <Bb>}\n  \\row{Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_PREVIOUS,
         .before = OPEN "\\row{A^a | Bb}" CLOSE,
         .after = OPEN "\\row{A^a | Bb}" CLOSE},
        /* What it shows: the text of a scope, of a list, of the paragraphs of blocks, an object, no
         * comment and nothing of a note. */
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{A^a | \\strong{Bb} cc \\format(size: 9pt){\\emph{dd }}}" CLOSE,
         .after = OPEN "\\row{Aa | \\strong{<Bb} cc \\format(size: 9pt){\\emph{dd> }}}" CLOSE},
        {.operation = LITRYN_TABLE_NEXT,
         .before =
             OPEN "\\row{A^a | \\cell{\n-- n.\n\\list{\n\\item{Bb}\n\\item{Cc\n\ndd}\n}\n}}" CLOSE,
         .after = OPEN
         "\\row{Aa | \\cell{\n-- n.\n\\list{\n\\item{<Bb}\n\\item{Cc\n\ndd>}\n}\n}}" CLOSE},
        {.operation = LITRYN_TABLE_PREVIOUS,
         .before =
             OPEN "\\row{\\cell{\\block(inset: 2pt){Aa}\n\n\\image(src: \"a.png\")} | B^b}" CLOSE,
         .after =
             OPEN "\\row{\\cell{\\block(inset: 2pt){<Aa}\n\n\\image(src: \"a.png\")>} | Bb}" CLOSE},
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{A^a | Bb\\footnote{Cc}}" CLOSE,
         .after = OPEN "\\row{Aa | <Bb\\footnote{Cc}>}" CLOSE},
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{A^a | \\cell[[B | \\b ]]}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell[[<B | \\b >]]}" CLOSE},
        {.operation = LITRYN_TABLE_NEXT,
         .before = OPEN "\\row{A^a | \\strong{} }" CLOSE,
         .after = OPEN "\\row{Aa | \\strong{^} }" CLOSE},

        /* The cells a selection takes something of, not one whose text it only touches. */
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{<Aa | Bb}\n  \\row{>Dd | Ee}" CLOSE,
         .after = OPEN "\\row{^Dd | Ee}" CLOSE},
        {.operation = LITRYN_TABLE_ROWS_OUT,
         .before = OPEN "\\row{Aa | Bb<}\n  \\row{Dd | Ee>}\n  \\row{Gg | Hh}" CLOSE,
         .after = OPEN "\\row{Aa | Bb}\n  \\row{^Gg | Hh}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa< | \\cell{Bb} | >Cc}" CLOSE,
         .refusal = LITRYN_TABLE_ONE_CELL},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa< | >Bb}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2){^Aa\n\nBb}}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{Aa | \\cell{<} | \\cell{>}}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(span: 2){^}}" CLOSE},

        /* The whole table, with one of the gaps beside it: the caret goes to what stands after it,
         * else before it. */
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\n\\table{\\row{A^a}}\n\nafter}",
         .after = "\\paginate{Before\n\n^after}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{\n  Before\n  \\table{\\row{<Aa | Bb>}}\n\n  \\strong{after}\n}",
         .after = "\\paginate{\n  Before\n\n  \\strong{^after}\n}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{\r\n  Before\r\n\r\n  \\table{\\row{A^a}}\r\n  after\r\n}",
         .after = "\\paginate{\r\n  Before\r\n\r\n  ^after\r\n}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{\n\\strong{Before}\n\n\\table{\\row{A^a}}\n}",
         .after = "\\paginate{\n\\strong{Before^}\n}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{\n  \\table{\\row{A^a}}\n\n  after\n}",
         .after = "\\paginate{\n  ^after\n}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{\n  \\table{\\row{A^a}}\n}\n\\page",
         .after = "\\paginate{^\n}\n\\page"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{\\quote{\\table{\\row{A^a}}}}",
         .after = "\\paginate{\\quote{^}}"},
        /* Within a paragraph's lines, and in one of them. */
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\\table{\\row{A^a}}\nafter}",
         .after = "\\paginate{Before\n^after}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before \\table{\\row{A^a}} after}",
         .after = "\\paginate{Before ^after}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\\table{\\row{A^a}} after}",
         .after = "\\paginate{Before ^after}"},
        /* Comments beside it stay comments, and hyphens beside it text. */
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\n-- n.\n\\table{\\row{A^a}}\n\n-- m.\nafter}",
         .after = "\\paginate{Before\n\n-- n.\n\n-- m.\n^after}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\\table{\\row{A^a}} -- after}",
         .after = "\\paginate{Before\n^\\-- after}"},
        /* From its caption, with problems of its own rows, but not where it does not end. */
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\n\\table{\\row{Aa}\\row{Bb|Cc}\\caption{D^d}}}",
         .after = "\\paginate{Before^}"},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\n\\table{\\row{A^a}\n\nafter}",
         .refusal = LITRYN_TABLE_PROBLEM},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{B^efore\n\n\\table{\\row{Aa}}\n\nafter}",
         .refusal = LITRYN_TABLE_NO_CELL},
        {.operation = LITRYN_TABLE_OUT,
         .before = "\\paginate{Before\n\n\\table{\\row{A<a}}\n\naf>ter}",
         .refusal = LITRYN_TABLE_NO_CELL},
    };
    cases_stand(cases, COUNT(cases), "header rows, the cells beside one, and the whole table");
}

static void turns(void)
{
    static const table_case cases[] = {
        /* A bare cell becomes a `\cell`; what is selected stays so. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{A^a | Bb}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 90deg){A^a} | Bb}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{Aa | <Bb>}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(rotation: 180deg){<Bb>}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_RIGHT,
         .before = OPEN "\\row{Aa | Bb^}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(rotation:270deg){Bb^}}" CLOSE,
         .compact = true},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{Aa |^ \\strong{Bb} }" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(rotation: 90deg){^\\strong{Bb}} }" CLOSE},
        /* An empty one takes the caret between its braces. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{Aa | ^}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(rotation: 90deg){^}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{|^| Cc}" CLOSE,
         .after = OPEN "\\row{| \\cell(rotation: 90deg){^} | Cc}" CLOSE},
        /* Upright already. */
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{A^a | Bb}" CLOSE,
         .after = OPEN "\\row{A^a | Bb}" CLOSE},
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{Aa | ^}" CLOSE,
         .after = OPEN "\\row{Aa | ^}" CLOSE},

        /* A `\cell` takes the option, a new value or loses it, its others as they are. */
        {.operation = LITRYN_TABLE_TURN_RIGHT,
         .before = OPEN "\\row{\\cell(span: 2, fill: red){a^ \\| b} | c}" CLOSE,
         .after = OPEN "\\row{\\cell(span: 2, fill: red, rotation: 270deg){a^ \\| b} | c}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{\\cell(rotation: 90deg, fill: red){A^a}}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 180deg, fill: red){A^a}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{\\cell(rotation: 2 * quarter){<Aa>}}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 180deg){<Aa>}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{\\cell(rotation: 90deg){A^a}}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 90deg){A^a}}" CLOSE},
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{\\cell(fill: red, rotation: 90deg){<Aa>}}" CLOSE,
         .after = OPEN "\\row{\\cell(fill: red){<Aa>}}" CLOSE},
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{\\cell(rotation: quarter){A^a}}" CLOSE,
         .after = OPEN "\\row{\\cell{A^a}}" CLOSE},
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{\\cell(rotation: 0deg){A^a}}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 0deg){A^a}}" CLOSE},
        /* Text of several paragraphs, and literal groups, which stay as they are. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{\\cell{\n    Aa\n\n    b^b\n  }}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 90deg){\n    Aa\n\n    b^b\n  }}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{\\cell[=[A | ^a]=] | Bb}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 90deg)[=[A | ^a]=] | Bb}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row[[A | <a>]]" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 90deg)[[A | <a>]]}" CLOSE},
        /* Comments beside it stay where they stand. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{\n    -- n.\n    A^a\n    -- m.\n    | Bb\n  }" CLOSE,
         .after = OPEN "\\row{\n    -- n.\n    \\cell(rotation: 90deg){A^a}\n    -- m.\n    "
                       "| Bb\n  }" CLOSE},

        /* All cells of the rectangle, with those that span into it, but for what is so already. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{Aa | B<b | Cc}\n  \\row{Dd | \\cell(rotation: 90deg){Ee} | F>f}\n  "
                        "\\row{Gg | Hh | Ii}" CLOSE,
         .after = OPEN "\\row{Aa | \\cell(rotation: 90deg){B<b} | \\cell(rotation: 90deg){Cc}}\n  "
                       "\\row{Dd | \\cell(rotation: 90deg){Ee} | \\cell(rotation: 90deg){F>f}}\n  "
                       "\\row{Gg | Hh | Ii}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before =
             OPEN "\\row{\\cell(row-span: 2){Aa} | Bb}\n  \\row{<Cc}\n  \\row{Dd> | Ee}" CLOSE,
         .after =
             OPEN "\\row{\\cell(row-span: 2, rotation: 180deg){Aa} | Bb}\n  \\row{\\cell(rotation: "
                  "180deg){<Cc}}\n  \\row{\\cell(rotation: 180deg){Dd>} | \\cell(rotation: "
                  "180deg){Ee}}" CLOSE},
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{\\cell(rotation: 90deg){<Aa} | Bb}\n  \\row{ | \\cell(rotation: "
                        "270deg){Dd>}}" CLOSE,
         .after = OPEN "\\row{\\cell{<Aa} | Bb}\n  \\row{ | \\cell{Dd>}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{<| Bb>}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 90deg){<} | \\cell(rotation: 90deg){Bb>}}" CLOSE},
        /* Of a table whose rows do not agree, one cell. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{Aa | B^b}\n  \\row{\\cell(span: wide){Cc}}" CLOSE,
         .after = OPEN
         "\\row{Aa | \\cell(rotation: 90deg){B^b}}\n  \\row{\\cell(span: wide){Cc}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{Aa | B<b}\n  \\row{\\cell(span: wide){Cc>}}" CLOSE,
         .refusal = LITRYN_TABLE_NUMBER},

        /* What only an upright cell holds: a list, and beside a quarter turn a footnote and a drop
         * cap, its own and a block's; a note's own text is set elsewhere. */
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{Aa | \\cell{B^b\n\n\\quote{\\list{\\item{b}}}}}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{A<a | \\list{\\item{b}} | C>c}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},
        {.operation = LITRYN_TABLE_UPRIGHT,
         .before = OPEN "\\row{\\cell(rotation: 90deg){\\list{\\item{b^}}}}" CLOSE,
         .after = OPEN "\\row{\\cell{\\list{\\item{b^}}}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{A^a\\footnote{b}}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{A^a\\footnote{b\n\n\\list{\\item{c}}}}" CLOSE,
         .after =
             OPEN "\\row{\\cell(rotation: 180deg){A^a\\footnote{b\n\n\\list{\\item{c}}}}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{A^a\\endnote{b\n\n\\list{\\item{c}}}}" CLOSE,
         .after =
             OPEN "\\row{\\cell(rotation: 90deg){A^a\\endnote{b\n\n\\list{\\item{c}}}}}" CLOSE},
        {.operation = LITRYN_TABLE_TURN_RIGHT,
         .before = OPEN "\\row{\\cell(drop-cap: 2){A^a}}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},
        {.operation = LITRYN_TABLE_TURN_RIGHT,
         .before = OPEN "\\row{\\cell{A^a\n\n\\block(drop-cap: 2){b}}}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},
        {.operation = LITRYN_TABLE_TURN_OVER,
         .before = OPEN "\\row{\\cell(drop-cap: 2){A^a}}" CLOSE,
         .after = OPEN "\\row{\\cell(drop-cap: 2, rotation: 180deg){A^a}}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell(rotation: 180deg){<Aa} | \\list{\\item{b>}}}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell(rotation: 180deg){<Aa} | Bb\\footnote{c}>}" CLOSE,
         .after = OPEN "\\row{\\cell(rotation: 180deg, span: 2){^Aa\n\nBb\\footnote{c}}}" CLOSE},
        {.operation = LITRYN_TABLE_JOIN,
         .before = OPEN "\\row{\\cell(rotation: 270deg){<Aa} | Bb\\footnote{c}>}" CLOSE,
         .refusal = LITRYN_TABLE_UNTURNED},

        /* In no cell. */
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = OPEN "\\row{Aa}\n  \\caption{B^b}" CLOSE,
         .refusal = LITRYN_TABLE_NO_CELL},
        {.operation = LITRYN_TABLE_TURN_LEFT,
         .before = "\\paginate(p){\\table{\n  \\row{A^a | Bb}\n",
         .refusal = LITRYN_TABLE_PROBLEM},
    };
    cases_stand(cases, COUNT(cases), "cells turned and set upright, and what turned text refuses");
}

/* Tables of random cells, written in random ways, against a reference: a grid of places, each
 * with the number of the cell that covers it, which is the same for the places of one. */

#define SIDE 16 /* The most rows or columns one has, new ones counted. */
#define CELLS (SIDE * SIDE)

typedef struct grid
{
    size_t rows, columns;
    int at[SIDE][SIDE]; /* From 0 those of the source, below 0 new ones. */
    int fresh;          /* The last new one's number. */
    int from[SIDE];     /* Each row's place in the source, -1 for a new one. */
    size_t header, footer;
    int widths[SIDE]; /* The width of each column by its number; 0 for none are written. */
    int into;         /* A cell that has the texts of others too, */
    int joined[CELLS];
    size_t joins;      /* so many. */
    int turned[CELLS]; /* The degrees each cell of the source is turned by. */
} grid;

/* How its source writes it. */
typedef struct drawing
{
    char text[16384];
    size_t length;
    bool empty[CELLS];   /* The cell holds no text. */
    size_t place[CELLS]; /* Where what it holds starts. */
    int comments[CELLS]; /* The row each comment stands in, -1 for one between them. */
    size_t comment_count;
} drawing;

static size_t draw(litryn_u64 *state, size_t below)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return (size_t)(*state >> 11) % below;
}

/* Whether the place is its cell's first. */
static bool begins(const grid *g, size_t r, size_t c)
{
    return (!r || g->at[r - 1][c] != g->at[r][c]) && (!c || g->at[r][c - 1] != g->at[r][c]);
}

/* Whether a cell begins in the row. */
static bool begun(const grid *g, size_t r)
{
    bool any = false;
    for (size_t c = 0; c < g->columns; ++c)
    {
        any = any || begins(g, r, c);
    }
    return any;
}

/* The places from [r, c) on that the cell there covers. */
static void extent(const grid *g, size_t r, size_t c, size_t *rows, size_t *columns)
{
    *rows = *columns = 1;
    while (r + *rows < g->rows && g->at[r + *rows][c] == g->at[r][c])
    {
        ++*rows;
    }
    while (c + *columns < g->columns && g->at[r][c + *columns] == g->at[r][c])
    {
        ++*columns;
    }
}

/* Cells of one to three rows and columns, none out of the header or into the footer: false where a
 * row has none of its own, which no source can write. */
static bool drawn(grid *g, litryn_u64 *state)
{
    int next = 0;
    *g = (grid){.rows = 1 + draw(state, 5), .columns = 1 + draw(state, 5), .fresh = -1, .into = -1};
    g->header = draw(state, 3) ? 0 : 1 + draw(state, g->rows);
    g->footer = draw(state, 3) || g->header == g->rows ? 0 : 1 + draw(state, g->rows - g->header);
    const bool widths = draw(state, 2);
    for (size_t c = 0; c < g->columns; ++c)
    {
        g->widths[c] = widths ? 1 + (int)c : 0;
    }
    memset(g->at, 0xff, sizeof(g->at));
    for (size_t r = 0; r < g->rows; ++r)
    {
        const size_t limit = r < g->header             ? g->header
                             : r < g->rows - g->footer ? g->rows - g->footer
                                                       : g->rows;
        g->from[r] = (int)r;
        for (size_t c = 0; c < g->columns; ++c)
        {
            if (g->at[r][c] != -1)
            {
                continue;
            }
            const size_t high = 1 + draw(state, 2) * draw(state, 3);
            const size_t wide = 1 + draw(state, 2) * draw(state, 3);
            for (size_t k = 0; k < wide && c + k < g->columns && g->at[r][c + k] == -1; ++k)
            {
                for (size_t i = 0; i < high && r + i < limit; ++i)
                {
                    g->at[r + i][c + k] = next;
                }
            }
            g->turned[next++] = draw(state, 4) ? 0 : 90 * (int)(1 + draw(state, 3));
        }
        if (!begun(g, r))
        {
            return false;
        }
    }
    return true;
}

static void add(drawing *d, const char *text)
{
    const size_t length = strlen(text);
    CHECK(d->length + length < sizeof(d->text));
    memcpy(d->text + d->length, text, length + 1);
    d->length += length;
}

/* A comment on a line of its own, of the row `row`. */
static void add_comment(drawing *d, int row)
{
    char text[40];
    const bool line = d->length > 5 && !strcmp(d->text + d->length - 5, "\n    ");
    (void)snprintf(text, sizeof(text), "%s-- n%zu.\n    ", line ? "" : "\n    ", d->comment_count);
    d->comments[d->comment_count++] = row;
    add(d, text);
}

static void add_cell(drawing *d, const grid *g, size_t r, size_t c, litryn_u64 *state)
{
    static const char *const literal[] = {"[[", "]]", "[=[", "]=]"};
    const int cell = g->at[r][c];
    size_t rows;
    size_t columns;
    char text[80];
    extent(g, r, c, &rows, &columns);
    const bool call = rows > 1 || columns > 1 || g->turned[cell] || !draw(state, 3);
    const size_t group = call && !draw(state, 4) ? 1 + draw(state, 2) : 0;
    d->empty[cell] = !group && !draw(state, 4);
    if (call)
    {
        char options[4][24];
        const bool written[4] = {columns > 1, rows > 1, !draw(state, 3), g->turned[cell] != 0};
        const size_t first = draw(state, 4);
        const char *between = "(";
        (void)snprintf(options[0], sizeof(options[0]), "span: %zu", columns);
        (void)snprintf(options[1], sizeof(options[1]), "row-span: %zu", rows);
        (void)snprintf(options[2], sizeof(options[2]), "fill: sand");
        (void)snprintf(options[3], sizeof(options[3]), "rotation: %ddeg", g->turned[cell]);
        add(d, "\\cell");
        for (size_t i = first; i < first + 4; ++i)
        {
            if (written[i % 4])
            {
                add(d, between);
                add(d, options[i % 4]);
                between = ", ";
            }
        }
        add(d, *between == ',' ? ")" : "");
        add(d, group ? literal[group * 2 - 2] : "{");
    }
    d->place[cell] = d->length;
    (void)snprintf(text, sizeof(text), "c%d", cell);
    add(d, d->empty[cell] ? "" : text);
    add(d, !call ? "" : group ? literal[group * 2 - 1] : "}");
}

/* Its source, with comments anywhere they may stand. */
static void write(drawing *d, const grid *g, litryn_u64 *state)
{
    static const char *const bars[] = {" | ", " | ", " | ", "|", " |\n    ", "\n    | "};
    static const char *const gaps[] = {"\n  ", "\n  ", "", " ", "\n\n  "};
    char text[80];
    const char *const bar = bars[draw(state, 6)];
    const char *const gap = gaps[draw(state, 5)];
    const bool comments = draw(state, 2);
    d->length = d->comment_count = 0;
    add(d, "Before.\n\n\\table");
    if (g->header || g->footer || g->widths[0])
    {
        const char *between = "(";
        if (g->header)
        {
            (void)snprintf(text, sizeof(text), "(header-rows: %zu", g->header);
            add(d, text);
            between = ", ";
        }
        for (size_t c = 0; g->widths[0] && c < g->columns; ++c)
        {
            (void)snprintf(text, sizeof(text), "%s%s%dfr", c ? ", " : between,
                           c ? "" : "column-widths: [", g->widths[c]);
            add(d, text);
        }
        add(d, g->widths[0] ? "]" : "");
        between = g->widths[0] ? ", " : between;
        if (g->footer)
        {
            (void)snprintf(text, sizeof(text), "%sfooter-rows: %zu", between, g->footer);
            add(d, text);
        }
        add(d, ")");
    }
    add(d, "{");
    for (size_t r = 0; r < g->rows; ++r)
    {
        bool first = true;
        add(d, gap);
        if (comments && !draw(state, 4))
        {
            add_comment(d, -1);
        }
        add(d, "\\row{");
        for (size_t c = 0; c < g->columns; ++c)
        {
            if (!begins(g, r, c))
            {
                continue;
            }
            const bool before = comments && !first && !draw(state, 6);
            const bool after = comments && !draw(state, 5);
            if (before)
            {
                add_comment(d, (int)r);
            }
            add(d, first ? "" : before || after ? after ? before ? "|" : " |" : "| " : bar);
            if (after)
            {
                add_comment(d, (int)r);
            }
            add_cell(d, g, r, c, state);
            first = false;
        }
        if (comments && !draw(state, 6))
        {
            add_comment(d, (int)r);
        }
        add(d, "}");
    }
    add(d, draw(state, 2) ? "\n}" : "}");
    add(d, "\n\nAfter.");
}

/* The reference: what each command makes of the grid. */

static void rows_in(grid *g, size_t at, size_t count)
{
    CHECK(g->rows + count <= SIDE);
    for (size_t r = g->rows; r-- > at;)
    {
        memcpy(g->at[r + count], g->at[r], sizeof(g->at[r]));
        g->from[r + count] = g->from[r];
    }
    for (size_t r = at; r < at + count; ++r)
    {
        for (size_t c = 0; c < g->columns; ++c)
        {
            const bool through = at && at < g->rows && g->at[at - 1][c] == g->at[at + count][c];
            g->at[r][c] = through ? g->at[at - 1][c] : --g->fresh;
        }
        g->from[r] = -1;
    }
    g->footer += at > g->rows - g->footer && g->footer ? count : 0;
    g->header += at < g->header ? count : 0;
    g->rows += count;
}

static void row_out(grid *g, size_t at)
{
    g->footer -= at >= g->rows - g->footer;
    g->header -= at < g->header;
    --g->rows;
    for (size_t r = at; r < g->rows; ++r)
    {
        memcpy(g->at[r], g->at[r + 1], sizeof(g->at[r]));
        g->from[r] = g->from[r + 1];
    }
}

/* The rows that no cell begins in go. */
static void rows_kept(grid *g)
{
    for (size_t r = g->rows; r-- > 0;)
    {
        if (!begun(g, r))
        {
            row_out(g, r);
        }
    }
}

/* New columns before `at`, each as wide as one from `like` on. */
static void columns_in(grid *g, size_t at, size_t count, size_t like)
{
    int widths[SIDE];
    CHECK(g->columns + count <= SIDE);
    memcpy(widths, g->widths, sizeof(widths));
    memmove(g->widths + at + count, widths + at, (g->columns - at) * sizeof(widths[0]));
    memcpy(g->widths + at, widths + like, count * sizeof(widths[0]));
    for (size_t r = 0; r < g->rows; ++r)
    {
        int *const row = g->at[r];
        const bool through = at && at < g->columns && row[at - 1] == row[at];
        memmove(row + at + count, row + at, (g->columns - at) * sizeof(row[0]));
        for (size_t c = at; c < at + count; ++c)
        {
            row[c] = through ? row[at - 1] : --g->fresh;
        }
    }
    g->columns += count;
}

static void columns_out(grid *g, size_t at, size_t count)
{
    for (size_t r = 0; r < g->rows; ++r)
    {
        memmove(g->at[r] + at, g->at[r] + at + count,
                (g->columns - at - count) * sizeof(g->at[r][0]));
    }
    memmove(g->widths + at, g->widths + at + count,
            (g->columns - at - count) * sizeof(g->widths[0]));
    g->columns -= count;
    rows_kept(g);
}

/* The smallest rectangle of whole cells that holds the cells `a` and `b`; without `whole`, only
 * the one round those two. */
static void rectangle(const grid *g, int a, int b, bool whole, size_t top[2], size_t past[2])
{
    top[0] = top[1] = SIDE;
    past[0] = past[1] = 0;
    for (bool grown = true; grown;)
    {
        grown = false;
        for (size_t r = 0; r < g->rows; ++r)
        {
            for (size_t c = 0; c < g->columns; ++c)
            {
                const int cell = g->at[r][c];
                bool in = cell == a || cell == b;
                for (size_t i = top[0]; whole && !in && i < past[0]; ++i)
                {
                    for (size_t k = top[1]; k < past[1]; ++k)
                    {
                        in = in || g->at[i][k] == cell;
                    }
                }
                if (in && (r < top[0] || r >= past[0] || c < top[1] || c >= past[1]))
                {
                    top[0] = r < top[0] ? r : top[0];
                    top[1] = c < top[1] ? c : top[1];
                    past[0] = r >= past[0] ? r + 1 : past[0];
                    past[1] = c >= past[1] ? c + 1 : past[1];
                    grown = true;
                }
            }
        }
    }
}

static void join(grid *g, const size_t top[2], const size_t past[2])
{
    g->into = g->at[top[0]][top[1]];
    for (size_t r = top[0]; r < past[0]; ++r)
    {
        for (size_t c = top[1]; c < past[1]; ++c)
        {
            if (begins(g, r, c) || (r == top[0] && c == top[1]))
            {
                g->joined[g->joins++] = g->at[r][c];
            }
        }
    }
    for (size_t r = top[0]; r < past[0]; ++r)
    {
        for (size_t c = top[1]; c < past[1]; ++c)
        {
            g->at[r][c] = g->into;
        }
    }
    rows_kept(g);
}

/* The refusal the reference gives, `g` changed as the command would where it gives none. */
static litryn_table_refusal reference(grid *g, litryn_table_operation operation, int a, int b)
{
    size_t top[2];
    size_t past[2];
    const bool one = a == b;
    rectangle(g, a, b, operation == LITRYN_TABLE_JOIN, top, past);
    const size_t rows = one ? 1 : past[0] - top[0];
    const size_t columns = one ? 1 : past[1] - top[1];
    switch (operation)
    {
        case LITRYN_TABLE_JOIN:
            if (one)
            {
                return LITRYN_TABLE_ONE_CELL;
            }
            join(g, top, past);
            for (size_t r = 1; r < g->rows; ++r)
            {
                /* The rows the joined cell stands in are all the header's, all the footer's, or
                 * all others. */
                const size_t c = top[1];
                const bool here = g->at[r][c] == g->into && g->at[r - 1][c] == g->into;
                if (here && (r == g->header || r == g->rows - g->footer))
                {
                    return LITRYN_TABLE_ACROSS;
                }
            }
            break;
        case LITRYN_TABLE_ROW_ABOVE:
            rows_in(g, top[0], rows);
            break;
        case LITRYN_TABLE_ROW_BELOW:
            rows_in(g, past[0], rows);
            break;
        case LITRYN_TABLE_COLUMN_BEFORE:
            columns_in(g, top[1], columns, top[1]);
            break;
        case LITRYN_TABLE_COLUMN_AFTER:
            columns_in(g, past[1], columns, one ? past[1] - 1 : top[1]);
            break;
        case LITRYN_TABLE_ROWS_OUT:
            if (past[0] - top[0] == g->rows)
            {
                return LITRYN_TABLE_LAST_ROW;
            }
            for (size_t r = top[0]; r < past[0]; ++r)
            {
                row_out(g, top[0]);
            }
            break;
        case LITRYN_TABLE_COLUMNS_OUT:
            if (past[1] - top[1] == g->columns)
            {
                return LITRYN_TABLE_LAST_COLUMN;
            }
            columns_out(g, top[1], past[1] - top[1]);
            break;
        case LITRYN_TABLE_HEADER:
            if (g->header)
            {
                g->header = 0;
                break;
            }
            for (g->header = 1; g->header < g->rows; ++g->header)
            {
                bool over = false;
                for (size_t c = 0; c < g->columns; ++c)
                {
                    over = over || g->at[g->header][c] == g->at[g->header - 1][c];
                }
                if (!over)
                {
                    break;
                }
            }
            g->footer = g->header + g->footer > g->rows ? g->rows - g->header : g->footer;
            break;
        case LITRYN_TABLE_WHOLE:
            break; /* No row or cell of it changes. */
        case LITRYN_TABLE_UPRIGHT:
        case LITRYN_TABLE_TURN_LEFT:
        case LITRYN_TABLE_TURN_OVER:
        case LITRYN_TABLE_TURN_RIGHT:
            for (size_t r = top[0]; r < past[0]; ++r)
            {
                for (size_t c = top[1]; c < past[1]; ++c)
                {
                    g->turned[g->at[r][c]] = 90 * ((int)operation - (int)LITRYN_TABLE_UPRIGHT);
                }
            }
            break;
        case LITRYN_TABLE_NEXT:
        case LITRYN_TABLE_PREVIOUS:
        case LITRYN_TABLE_OUT:
            break;
    }
    return LITRYN_TABLE_DONE;
}

/* The degrees written after `rotation: ` in the options of the cell, 0 without. */
static int turned_by(const char *text, const litryn_table_form_cell *cell)
{
    static const char name[] = "rotation: ";
    const char *const at = strstr(text + cell->start, name);
    return at && at < text + cell->held ? atoi(at + strlen(name)) : 0;
}

/* Whether `text` holds the table of the grid: each place in the cell that covers it, each cell
 * with its text, the counts and the widths, and the comments of what is left. */
static bool holds(const char *text, const grid *g, const drawing *d, size_t at)
{
    const litryn_allocator a = litryn_allocator_system();
    parsed p = parse(text);
    litryn_table_form form;
    bool found = false;
    bool held = true;
    CHECK(litryn_table_read(a, p.source, 1, p.syntax, at, at, &form, &found) == LITRYN_OK);
    const litryn_table_form_cell *const cells = form.cells.data;
    held = found && form.whole && form.even && form.counted && form.parted &&
           form.rows.length == g->rows && form.columns == g->columns && form.cells.length < CELLS;
    for (size_t k = 0; held && k < form.cells.length; ++k)
    {
        const litryn_table_form_cell *const cell = &cells[k];
        char want[1024] = "";
        size_t length = 0;
        size_t rows;
        size_t columns;
        const int number = g->at[cell->row][cell->column];
        extent(g, cell->row, cell->column, &rows, &columns);
        held = begins(g, cell->row, cell->column) && cell->rows == rows && cell->columns == columns;
        for (size_t i = 0; number >= 0 && i < (number == g->into ? g->joins : 1); ++i)
        {
            const int part = number == g->into ? g->joined[i] : number;
            if (!d->empty[part])
            {
                length += (size_t)snprintf(want + length, sizeof(want) - length, "%sc%d",
                                           length ? "\n\n" : "", part);
            }
        }
        held = held && cell->held_end - cell->held == length &&
               !memcmp(text + cell->held, want, length) &&
               turned_by(text, cell) == (number < 0 ? 0 : g->turned[number]);
    }
    /* Each of its first and last rows and its widths, and no other option than before. */
    size_t header = 0;
    size_t footer = 0;
    CHECK(litryn_table_count(p.source, 1, p.syntax, form.node, "header-rows", &header) ==
          LITRYN_OK);
    CHECK(litryn_table_count(p.source, 1, p.syntax, form.node, "footer-rows", &footer) ==
          LITRYN_OK);
    held = held && header == g->header && footer == g->footer;
    const char *width = strstr(text, "column-widths: [");
    held = held && (width != NULL) == (g->widths[0] != 0);
    if (held && width)
    {
        width += strlen("column-widths: [");
        for (size_t c = 0; c < g->columns; ++c)
        {
            char want[16];
            (void)snprintf(want, sizeof(want), "%dfr%c", g->widths[c],
                           c + 1 < g->columns ? ',' : ']');
            if (*width == ' ')
            {
                ++width;
            }
            const size_t length = strlen(want);
            if (strncmp(width, want, length))
            {
                held = false;
                break;
            }
            width += length;
        }
    }
    /* The comments of the rows that are left, and those between them, are comments still. */
    size_t comments = 0;
    for (size_t node = 0; node < litryn_syntax_tree_node_count(p.syntax); ++node)
    {
        litryn_syntax_node_info info;
        CHECK(litryn_syntax_tree_node(p.syntax, node, &info) == LITRYN_OK);
        comments += info.kind == LITRYN_SYNTAX_COMMENT;
    }
    for (size_t i = 0; i < d->comment_count; ++i)
    {
        bool stays = d->comments[i] < 0;
        char want[32];
        (void)snprintf(want, sizeof(want), "-- n%zu.", i);
        for (size_t r = 0; r < g->rows; ++r)
        {
            stays = stays || g->from[r] == d->comments[i];
        }
        held = held && (strstr(text, want) != NULL) == stays;
        comments -= stays;
    }
    held = held && !comments;
    litryn_table_form_destroy(&form);
    parsed_destroy(&p);
    return held;
}

static void random_tables(void)
{
    static grid g;
    static drawing d;
    static char after[sizeof(d.text) * 2];
    const litryn_allocator a = litryn_allocator_system();
    const size_t tables = test_size_reduced() ? 400 : 6000;
    litryn_u64 state = 88172645463325252u;
    size_t made = 0;
    size_t refused = 0;
    for (size_t t = 0; t < tables; ++t)
    {
        while (!drawn(&g, &state))
        {
        }
        write(&d, &g, &state);
        parsed p = parse(d.text);
        for (litryn_table_operation o = LITRYN_TABLE_JOIN; o <= LITRYN_TABLE_TURN_RIGHT; ++o)
        {
            if (o == LITRYN_TABLE_NEXT || o == LITRYN_TABLE_PREVIOUS || o == LITRYN_TABLE_OUT)
            {
                continue;
            }
            static grid then;
            const int from = g.at[draw(&state, g.rows)][draw(&state, g.columns)];
            const int to =
                draw(&state, 3) ? g.at[draw(&state, g.rows)][draw(&state, g.columns)] : from;
            /* A caret at the text of one, or a selection from that to the end of another's. */
            const bool turned = d.place[from] > d.place[to];
            const int last = turned ? from : to;
            char text[16];
            const int length = snprintf(text, sizeof(text), "c%d", last);
            const size_t ends[2] = {d.place[turned ? to : from],
                                    d.place[last] +
                                        (from == to || d.empty[last] ? 0 : (size_t)length)};
            litryn_table_change change;
            then = g;
            const litryn_table_refusal refusal = reference(&then, o, from, to);
            CHECK(edit(a, &p, ends, o, false, &change) == LITRYN_OK);
            changed(d.text, &change, after, sizeof(after));
            const bool right =
                change.refusal == refusal &&
                (refusal == LITRYN_TABLE_DONE
                     ? holds(after, &then, &d, (size_t)(strstr(after, "\\row{") - after))
                     : !strcmp(after, d.text));
            if (!right)
            {
                fprintf(stderr, "table %zu, operation %d from c%d to c%d (%d):\n%s\nmade\n%s\n", t,
                        o, from, to, change.refusal, d.text, after);
            }
            CHECK(right);
            made += refusal == LITRYN_TABLE_DONE;
            refused += refusal != LITRYN_TABLE_DONE;
            litryn_table_change_destroy(&change);
        }
        parsed_destroy(&p);
    }
    CHECK(made > tables && refused);
    printf("PASS %zu tables: %zu commands make the grid the reference makes, %zu refused\n", tables,
           made, refused);
}

int main(void)
{
    joins();
    rows();
    columns();
    others();
    turns();
    random_tables();
    return EXIT_SUCCESS;
}
