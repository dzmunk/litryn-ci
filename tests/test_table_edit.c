#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "table_edit.h"
#include "test.h"
#include <string.h>

/* `text` with the cells from the first byte of `from` to the first byte of `to` joined (each
 * named by a unique piece of text): `expected` is the text after the edit, or NULL when the
 * planner refuses. Every allocation is then refused in turn, each refused whole. */
static bool join_case(const char *text, const char *from, const char *to, bool compact,
                      const char *expected)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_source_id id = {94};
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, id, &authored) == LITRYN_OK);
    CHECK(strstr(text, from) && strstr(text, to));
    const size_t first = (size_t)(strstr(text, from) - text);
    const size_t last = (size_t)(strstr(text, to) - text);
    litryn_vector bytes;
    CHECK(litryn_vector_init(&bytes, a, 1, 1) == LITRYN_OK);
    litryn_source_edit edit;
    const litryn_result r =
        litryn_table_join_plan(a, source, id, 1, authored, first, last, compact, &bytes, &edit);
    if (!expected)
    {
        if (r != LITRYN_ERROR_INVALID_ARGUMENT)
            fprintf(stderr, "join not refused (%d): %s\n", r, text);
        CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT && !bytes.length);
    }
    else
    {
        if (r != LITRYN_OK)
            fprintf(stderr, "join refused (%d): %s\n", r, text);
        CHECK(r == LITRYN_OK);
        const size_t length = strlen(text);
        char after[1024];
        CHECK(length - edit.delete_length + edit.insert_length < sizeof(after));
        memcpy(after, text, edit.start);
        if (edit.insert_length)
            memcpy(after + edit.start, edit.insert, edit.insert_length);
        memcpy(after + edit.start + edit.insert_length, text + edit.start + edit.delete_length,
               length - edit.start - edit.delete_length);
        after[length - edit.delete_length + edit.insert_length] = 0;
        if (strcmp(after, expected))
            fprintf(stderr, "joined: %s\nexpected %s\n", after, expected);
        CHECK(!strcmp(after, expected));
        test_allocator_state memory = {0};
        litryn_vector_clear(&bytes);
        CHECK(litryn_table_join_plan(test_allocator_make(&memory), source, id, 1, authored, first,
                                     last, compact, &bytes, &edit) == LITRYN_OK);
        const size_t sites = memory.attempts;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            litryn_vector_clear(&bytes);
            memory.fail_on_attempt = memory.attempts + fail;
            CHECK(litryn_table_join_plan(test_allocator_make(&memory), source, id, 1, authored,
                                         first, last, compact, &bytes,
                                         &edit) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  !memory.live_count && !bytes.length);
        }
    }
    litryn_vector_destroy(&bytes);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

#define OPEN "\\paginate(p){\\table{\n  "
#define CLOSE "}}\n"

static bool joins(void)
{
    /* Across a row, down a column, and over two of each; the rest of each row kept. */
    static const char grid[] = OPEN "\\row{Aa | Bb | Cc}\n  \\row{Dd | Ee | Ff}\n  \\row{Gg | Hh | "
                                    "Ii}" CLOSE;
    CHECK(join_case(grid, "Aa", "Bb", false,
                    OPEN "\\row{\\cell(span: 2){Aa\n\nBb} | Cc}\n  \\row{Dd | Ee | Ff}\n  "
                         "\\row{Gg | Hh | Ii}" CLOSE));
    CHECK(join_case(grid, "Aa", "Dd", false,
                    OPEN "\\row{\\cell(row-span: 2){Aa\n\nDd} | Bb | Cc}\n  \\row{Ee | Ff}\n  "
                         "\\row{Gg | Hh | Ii}" CLOSE));
    CHECK(join_case(grid, "Ee", "Ii", true,
                    OPEN "\\row{Aa | Bb | Cc}\n  \\row{Dd | \\cell(span:2,row-span:2){Ee\n\nFf\n\n"
                         "Hh\n\nIi}}\n  \\row{Gg}" CLOSE));
    /* From the last cell back to the first: the same rectangle. */
    CHECK(join_case(grid, "Ee", "Aa", false,
                    OPEN "\\row{\\cell(span: 2, row-span: 2){Aa\n\nBb\n\nDd\n\nEe} | Cc}\n  "
                         "\\row{Ff}\n  \\row{Gg | Hh | Ii}" CLOSE));
    /* A written cell keeps its options and takes the spans in its list's spacing (a new
     * list as the format setting writes one); an empty cell adds nothing. */
    CHECK(join_case(
        OPEN "\\row{\\cell(fill: sand){Aa} | | Cc}\n  \\row{Dd | Ee | Ff}" CLOSE, "Aa", "| Cc",
        false, OPEN "\\row{\\cell(fill: sand, span: 2){Aa} | Cc}\n  \\row{Dd | Ee | Ff}" CLOSE));
    CHECK(join_case(OPEN "\\row{\\cell{} | Bb}\n  \\row{Dd | Ee}" CLOSE, "\\cell", "Bb", false,
                    OPEN "\\row{\\cell(span: 2){Bb}}\n  \\row{Dd | Ee}" CLOSE));
    CHECK(join_case(OPEN "\\row{\\cell{} | Bb}\n  \\row{Dd | Ee}" CLOSE, "\\cell", "Bb", true,
                    OPEN "\\row{\\cell(span:2){Bb}}\n  \\row{Dd | Ee}" CLOSE));
    /* A cell spanning into the rectangle widens it. */
    CHECK(join_case(OPEN "\\row{Aa | Bb | Cc}\n  \\row{\\cell(span: 2){Dd} | Ff}" CLOSE, "Bb", "Bb",
                    false, NULL));
    CHECK(join_case(OPEN "\\row{Aa | Bb | Cc}\n  \\row{\\cell(span: 2){Dd} | Ff}\n  \\row{Gg | Hh "
                         "| Ii}" CLOSE,
                    "Bb", "Dd", false,
                    OPEN "\\row{\\cell(span: 2, row-span: 2){Aa\n\nBb\n\nDd} | Cc}\n  \\row{Ff}\n  "
                         "\\row{Gg | Hh | Ii}" CLOSE));
    /* A spanning cell joined takes the rectangle's spans in place of its own. */
    CHECK(join_case(
        OPEN "\\row{\\cell(row-span: 2){Aa} | Bb}\n  \\row{Ee}\n  \\row{Gg | Hh}" CLOSE, "Aa", "Gg",
        false, OPEN "\\row{\\cell(row-span: 3){Aa\n\nGg} | Bb}\n  \\row{Ee}\n  \\row{Hh}" CLOSE));
    /* Lines ending CR LF are joined with them. */
    CHECK(join_case("\\paginate(p){\\table{\r\n\\row{Aa | Bb}\r\n\\row{Dd | Ee}}}\r\n", "Aa", "Bb",
                    false,
                    "\\paginate(p){\\table{\r\n\\row{\\cell(span: 2){Aa\r\n\r\nBb}}\r\n\\row{Dd | "
                    "Ee}}}\r\n"));
    puts("PASS a table's cells joined across rows and columns as one edit: spans written, what "
         "they hold kept in order, rows and options kept, allocation refusal");
    return true;
}

static bool refusals(void)
{
    static const char grid[] = OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee}" CLOSE;
    /* One cell; a row left with no cell; bytes outside the table. */
    CHECK(join_case(grid, "Aa", "Aa", false, NULL));
    CHECK(join_case(grid, "Aa", "Ee", false, NULL));
    CHECK(join_case("Before " OPEN "\\row{Aa | Bb}" CLOSE, "Before", "Aa", false, NULL));
    /* Two tables. */
    CHECK(join_case(OPEN "\\row{Aa | Bb}}\n\\table{\\row{Cc | Dd}" CLOSE, "Aa", "Cc", false, NULL));
    /* A comment among what goes; a span not written as a number; text beside a written cell;
     * rows of different widths. */
    CHECK(join_case(OPEN "\\row{Aa | Bb -- note\n}\n  \\row{Dd | Ee}" CLOSE, "Aa", "Bb", false,
                    NULL));
    CHECK(join_case(OPEN "\\row{\\cell(span: 1 + 1){Aa} | Bb}\n  \\row{Dd | Ee | Ff}" CLOSE, "Bb",
                    "Ff", false, NULL));
    CHECK(join_case(OPEN "\\row{x \\cell{Aa} | Bb}\n  \\row{Dd | Ee}" CLOSE, "Aa", "Bb", false,
                    NULL));
    CHECK(join_case(OPEN "\\row{Aa | Bb}\n  \\row{Dd | Ee | Ff}" CLOSE, "Aa", "Bb", false, NULL));
    puts("PASS a join of one cell, emptying a row, outside one table, past a comment, an unread "
         "span or a malformed row is refused");
    return true;
}

int main(void)
{
    return joins() && refusals() ? EXIT_SUCCESS : EXIT_FAILURE;
}
