/* Where a block put in at the caret goes and how it is written (EDITING "Blocks at the caret"). In
 * a text here `<` and `>` stand round what is selected and `^` where the caret is, before and
 * after. */
#include "edit_fragment.h"
#include "edit_general.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
#include <string.h>

enum
{
    TEXT_ROOM = 2048
};

/* `text` without its marks, which `ends` are the places of. */
static void unmarked(const char *text, char *out, size_t ends[2])
{
    size_t length = 0;
    ends[0] = ends[1] = 0;
    for (; *text; ++text)
    {
        CHECK(length + 1 < TEXT_ROOM);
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

/* `text` as the plan leaves it, with the marks of its caret or selection. */
static void changed(const char *text, const litryn_source *source, const litryn_general_edit *plan,
                    char *out)
{
    const litryn_source_edit *edits;
    size_t count;
    CHECK(litryn_general_edit_batch(plan, source, &edits, &count) == LITRYN_OK);
    const litryn_authored_edit_post_selection post = litryn_general_edit_post(plan);
    char made[TEXT_ROOM];
    size_t at = 0;
    size_t length = 0;
    for (size_t i = 0; i <= count; ++i)
    {
        const bool last = i == count;
        const size_t to = last ? strlen(text) : edits[i].start;
        const size_t writes = last ? 0 : edits[i].insert_length;
        CHECK(to >= at && length + (to - at) + writes < TEXT_ROOM);
        memcpy(made + length, text + at, to - at);
        length += to - at;
        if (writes)
        {
            memcpy(made + length, edits[i].insert, writes);
        }
        length += writes;
        at = last ? to : to + edits[i].delete_length;
    }
    CHECK(post.start + post.length <= length && length + 3 < TEXT_ROOM);
    memcpy(out, made, post.start);
    out += post.start;
    *out++ = post.length ? '<' : '^';
    memcpy(out, made + post.start, post.length);
    out += post.length;
    if (post.length)
    {
        *out++ = '>';
    }
    memcpy(out, made + post.start + post.length, length - post.start - post.length);
    out[length - post.start - post.length] = 0;
}

typedef struct parsed
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
} parsed;

static bool parsed_open(const char *text, parsed *out)
{
    const litryn_allocator a = litryn_allocator_system();
    *out = (parsed){0};
    CHECK(litryn_source_create(a, text, strlen(text), &out->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &out->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &out->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(out->tokens, out->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(out->syntax, out->source, out->tokens, 1) == LITRYN_OK);
    return true;
}

static void parsed_close(parsed *p)
{
    litryn_syntax_tree_destroy(p->syntax);
    litryn_token_stream_destroy(p->tokens);
    litryn_source_destroy(p->source);
}

typedef struct insert_case
{
    const char *what;
    const char *before;
    const char *after; /* NULL where no body is left for it. */
    litryn_general_block_place where;
    unsigned outer;
    litryn_authored_edit_line_ending ending;
} insert_case;

/* One case, and that a refused allocation at any place refuses all of it. */
static bool case_stands(const insert_case *c)
{
    const litryn_allocator a = litryn_allocator_system();
    char text[TEXT_ROOM];
    char shown[TEXT_ROOM] = "nothing";
    size_t ends[2];
    unmarked(c->before, text, ends);
    parsed p;
    litryn_fragment *what = NULL;
    CHECK(parsed_open(text, &p));
    CHECK(litryn_fragment_read(a, c->what, strlen(c->what), &what) == LITRYN_OK && what);
    litryn_general_edit *plan = NULL;
    size_t place = 0;
    CHECK(litryn_general_edit_block_plan(a, p.source, 1, p.syntax, ends[0], ends[1], what, c->where,
                                         c->outer, c->ending, &plan, &place) == LITRYN_OK);
    if (plan)
    {
        changed(text, p.source, plan, shown);
    }
    const bool stands = c->after ? plan && !strcmp(shown, c->after) : !plan;
    if (!stands)
    {
        fprintf(stderr, "of       %s\nmade     %s\nexpected %s\n", c->before, shown,
                c->after ? c->after : "nothing");
    }
    litryn_general_edit_destroy(plan);
    test_allocator_state memory = {0};
    const litryn_allocator counted = test_allocator_make(&memory);
    CHECK(litryn_general_edit_block_plan(counted, p.source, 1, p.syntax, ends[0], ends[1], what,
                                         c->where, c->outer, c->ending, &plan,
                                         &place) == LITRYN_OK);
    litryn_general_edit_destroy(plan);
    const size_t sites = memory.attempts;
    CHECK(!memory.live_count);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        memory.fail_on_attempt = memory.attempts + fail;
        CHECK(litryn_general_edit_block_plan(counted, p.source, 1, p.syntax, ends[0], ends[1], what,
                                             c->where, c->outer, c->ending, &plan,
                                             &place) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !plan && !memory.live_count);
    }
    litryn_fragment_destroy(what);
    parsed_close(&p);
    return stands;
}

static size_t cases_stand(const insert_case *cases, size_t count, const char *what)
{
    size_t failed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        failed += !case_stands(&cases[i]);
    }
    printf("%s %zu of %zu %s\n", failed ? "FAIL" : "PASS", failed ? failed : count, count, what);
    return failed;
}

#define COUNT(x) (sizeof(x) / sizeof((x)[0]))
#define CONTENTS "\\contents(depth: 3)"
#define TABLE "\\table{\n  \\row{Heading | Heading}\n  \\row{Text | Text}\n}"
#define TITLE "\\title{Title}"
#define BREAK "\\break(page)"

static size_t after_the_paragraph(void)
{
    static const insert_case cases[] = {
        /* Between two paragraphs, from anywhere in the first; the caret goes to the next. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\nO^ne.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n^One.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        /* Behind a selection, which stays as it is. */
        {.what = CONTENTS,
         .before = "\\paginate{\n<One.\n\nTw>o.\n\nThree.\n}\n",
         .after = "\\paginate{\nOne.\n\nTwo.\n\n" CONTENTS "\n\n^Three.\n}\n"},
        /* At a text's end an empty paragraph follows what holds no caret. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.^\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^\\blankline\n}\n"},
        {.what = "\\equation{x}",
         .before = "\\paginate{\nOne.^\n}\n",
         .after = "\\paginate{\nOne.\n\n\\equation{x}^\n}\n"},
        /* The first of its own words is what one writes next. */
        {.what = TABLE,
         .before = "\\paginate{\nOne.^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n\\table{\n  \\row{<Heading> | Heading}\n  \\row{Text | "
                  "Text}\n}\n\nTwo.\n}\n"},
        {.what = "\\table{\n  \\row{ | }\n}",
         .before = "\\paginate{\nOne.^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n\\table{\n  \\row{ ^| }\n}\n\nTwo.\n}\n"},
        {.what = "\\figure{\n  \\image(\"a.png\")\n  \\caption{A picture}\n}",
         .before = "\\paginate{\nOne.^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n\\figure{\n  \\image(\"a.png\")\n  \\caption{<A "
                  "picture>}\n}\n\nTwo.\n}\n"},
        /* In place of an empty paragraph, on an empty line, and in an empty text. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\n\n^\\blankline\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\n^\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\n\n^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{^}\n",
         .after = "\\paginate{\n" CONTENTS "\n\n^\\blankline\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n^\n}\n",
         .after = "\\paginate{\n" CONTENTS "\n\n^\\blankline\n}\n"},
        /* The comment below a paragraph stays with it. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.^\n-- About it.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n-- About it.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        /* From inside a comment: behind the paragraph it stands with, or behind it alone. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\n-- Abo^ut it.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n-- About it.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n-- Abo^ut it.\nOne.\n\nTwo.\n}\n",
         .after = "\\paginate{\n-- About it.\nOne.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\n\n-- Abo^ut it.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n-- About it.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\n\n-- About it.^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n-- About it.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n-- Abo^ut it.\n}\n",
         .after = "\\paginate{\n-- About it.\n\n" CONTENTS "\n\n^\\blankline\n}\n"},
        /* Past a block among the paragraph's lines, to where it ends. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.^\n\\equation{x}\nmore.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\\equation{x}\nmore.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        /* The document's own line endings. */
        {.what = TABLE,
         .before = "\\paginate{\r\nOne.^\r\n}\r\n",
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF,
         .after = "\\paginate{\r\nOne.\r\n\r\n\\table{\r\n  \\row{<Heading> | Heading}\r\n  "
                  "\\row{Text | Text}\r\n}\r\n\r\n\\blankline\r\n}\r\n"},
    };
    return cases_stand(cases, COUNT(cases), "blocks after a paragraph");
}

static size_t which_body(void)
{
    static const insert_case cases[] = {
        /* After what holds one paragraph's words, or sets one alone. */
        {.what = CONTENTS,
         .before = "\\paginate{\nOne \\strong{two^}.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne \\strong{two}.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n\\heading{One^}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\heading{One}\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n\\quote{One.^}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\quote{One.}\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n\\block(align: center){\n  \\quote{One.^}\n}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\block(align: center){\n  \\quote{One.}\n}\n\n" CONTENTS
                  "\n\n^Two.\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n\\verbatim{one^}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\verbatim{one}\n\n" CONTENTS "\n\n^Two.\n}\n"},
        /* Within what holds several. */
        {.what = CONTENTS,
         .before = "\\paginate{\n\\quote{\n  One.^\n\n  Two.\n}\n}\n",
         .after = "\\paginate{\n\\quote{\n  One.\n\n  " CONTENTS "\n\n  ^Two.\n}\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n\\quote{\n  One.\n\n  Two.^\n}\n}\n",
         .after =
             "\\paginate{\n\\quote{\n  One.\n\n  Two.\n\n  " CONTENTS "\n\n  ^\\blankline\n}\n}\n"},
        /* In an item, a cell, a note, a frame and a header: on lines of its own, as deep as
         * these. */
        {.what = TABLE,
         .before = "\\paginate{\n\\list{\n  \\item{One.^}\n  \\item{Two.}\n}\n}\n",
         .after = "\\paginate{\n\\list{\n  \\item{One.\n\n    \\table{\n      \\row{<Heading> | "
                  "Heading}\n      \\row{Text | Text}\n    }\n\n    \\blankline\n  }\n  "
                  "\\item{Two.}\n}\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\n\\table{\n  \\row{\\cell{A^} | B}\n}\n}\n",
         .after = "\\paginate{\n\\table{\n  \\row{\\cell{A\n\n    " CONTENTS
                  "\n\n    ^\\blankline\n  } | B}\n}\n}\n"},
        /* The lines of code are its text; the one its brace stands on is not. */
        {.what = "\\verbatim{\n  a\n    b\n}",
         .before = "\\paginate{\n\\list{\n  \\item{One.^}\n}\n}\n",
         .after = "\\paginate{\n\\list{\n  \\item{One.\n\n    \\verbatim{\n  a\n    b^\n    }\n  "
                  "}\n}\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate{\nOne.\\footnote{Note.^} More.\n}\n",
         .after =
             "\\paginate{\nOne.\\footnote{Note.\n\n  " CONTENTS "\n\n  ^\\blankline\n} More.\n}\n"},
        {.what = CONTENTS,
         .before = "\\page{\n  \\frame(width: 5cm){One.^}\n}\n",
         .after = "\\page{\n  \\frame(width: 5cm){One.\n\n    " CONTENTS
                  "\n\n    ^\\blankline\n  }\n}\n"},
        {.what = "\\equation{x}",
         .before = "\\page{\n  \\frame(width: 5cm){^}\n}\n",
         .after = "\\page{\n  \\frame(width: 5cm){\\equation{x}^}\n}\n"},
        {.what = CONTENTS,
         .before = "\\paginate(header: {One.^}){\nTwo.\n}\n",
         .after = "\\paginate(header: {One.\n\n  " CONTENTS "\n\n  ^\\blankline\n}){\nTwo.\n}\n"},
        /* A bare cell takes none: after the table; nor does code or the document's root. */
        {.what = CONTENTS,
         .before = "\\paginate{\n\\table{\n  \\row{A^ | B}\n}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\table{\n  \\row{A | B}\n}\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS, .before = "^\n\\paginate{\nOne.\n}\n"},
        /* Further out, where what it is may not stand: never out of its text. */
        {.what = CONTENTS,
         .outer = 1,
         .before = "\\paginate{\n\\table{\n  \\row{\\cell{A^} | B}\n}\n}\n",
         .after = "\\paginate{\n\\table{\n  \\row{\\cell{A} | B}\n}\n\n" CONTENTS
                  "\n\n^\\blankline\n}\n"},
        {.what = CONTENTS,
         .outer = 1,
         .before = "\\paginate{\nOne.\\footnote{Note.^} More.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\\footnote{Note.} More.\n\n" CONTENTS "\n\n^Two.\n}\n"},
        {.what = CONTENTS, .outer = 1, .before = "\\paginate{\nOne.^\n}\n"},
        {.what = CONTENTS,
         .outer = 1,
         .before = "\\paginate{\nOne.\n}\n\\page{\\frame(width: 5cm){One.^}}\n"},
    };
    return cases_stand(cases, COUNT(cases), "bodies a block goes into");
}

static size_t titles(void)
{
    static const insert_case cases[] = {
        {.what = TITLE,
         .where = LITRYN_GENERAL_BLOCK_FIRST,
         .before = "\\paginate{\nOne.\n\nTwo.^\n}\n",
         .after = "\\paginate{\n\\title{<Title>}\n\nOne.\n\nTwo.\n}\n"},
        {.what = TITLE,
         .where = LITRYN_GENERAL_BLOCK_FIRST,
         .before = "\\paginate{^}\n",
         .after = "\\paginate{\n\\title{<Title>}\n}\n"},
        {.what = TITLE,
         .where = LITRYN_GENERAL_BLOCK_FIRST,
         .before = "\\paginate{\n-- About it.\n\\list{\n  \\item{One.^}\n}\n}\n",
         .after = "\\paginate{\n\\title{<Title>}\n\n-- About it.\n\\list{\n  \\item{One.}\n}\n}\n"},
        {.what = TITLE,
         .where = LITRYN_GENERAL_BLOCK_FIRST,
         .before = "\\page{\n  \\frame(width: 5cm){One.^}\n}\n",
         .after = "\\page{\n  \\frame(width: 5cm){\n    \\title{<Title>}\n\n    One.\n  }\n}\n"},
        {.what = TITLE, .where = LITRYN_GENERAL_BLOCK_FIRST, .before = "^\\paginate{}\n"},
    };
    return cases_stand(cases, COUNT(cases), "titles");
}

static size_t breaks(void)
{
    static const insert_case cases[] = {
        /* At a paragraph's end, at the next one's start, and in the middle of one. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne.^\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n" BREAK "\n\n^Two.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne.\n\n^Two.\n}\n",
         .after = "\\paginate{\nOne.\n\n" BREAK "\n\n^Two.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne ^two.\n}\n",
         .after = "\\paginate{\nOne\n\n" BREAK "\n\n^two.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne.^\n}\n",
         .after = "\\paginate{\nOne.\n\n" BREAK "\n\n^\\blankline\n}\n"},
        /* What is selected goes. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne <two> three.\n}\n",
         .after = "\\paginate{\nOne\n\n" BREAK "\n\n^three.\n}\n"},
        /* An empty paragraph keeps its page, so that two breaks make one. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{^}\n",
         .after = "\\paginate{\n\\blankline\n\n" BREAK "\n\n^\\blankline\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n\\blankline\n\n" BREAK "\n\n^\\blankline\n}\n",
         .after = "\\paginate{\n\\blankline\n\n" BREAK "\n\n\\blankline\n\n" BREAK
                  "\n\n^\\blankline\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne.\n\n" BREAK "\n\n^Two.\n}\n",
         .after = "\\paginate{\nOne.\n\n" BREAK "\n\n\\blankline\n\n" BREAK "\n\n^Two.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n^One.\n}\n",
         .after = "\\paginate{\n\\blankline\n\n" BREAK "\n\n^One.\n}\n"},
        /* Both halves keep how they are written. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne \\strong{two ^three}.\n}\n",
         .after = "\\paginate{\nOne \\strong{two}\n\n" BREAK "\n\n\\strong{^three}.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne \\strong{^two}.\n}\n",
         .after = "\\paginate{\nOne\n\n" BREAK "\n\n\\strong{^two}.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n\\strong{One^} two.\n}\n",
         .after = "\\paginate{\n\\strong{One}\n\n" BREAK "\n\n^two.\n}\n"},
        /* A heading's first half keeps the id. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n\\heading(place, level: 2){One ^two}\n}\n",
         .after = "\\paginate{\n\\heading(place, level: 2){One}\n\n" BREAK
                  "\n\n\\heading(level: 2){^two}\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n\\heading{One^}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\heading{One}\n\n" BREAK "\n\n^Two.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n\\quote{One.^}\n\nTwo.\n}\n",
         .after = "\\paginate{\n\\quote{One.}\n\n" BREAK "\n\n^Two.\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\n\\quote{\n  One ^two.\n\n  Three.\n}\n}\n",
         .after = "\\paginate{\n\\quote{\n  One\n\n  " BREAK "\n\n  ^two.\n\n  Three.\n}\n}\n"},
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne.\n\n-- Abo^ut it.\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n-- About it.\n\n" BREAK "\n\n^Two.\n}\n"},
        /* An empty paragraph selected as the page selects one, by its marker, stays. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .before = "\\paginate{\nOne.\n\n<\\blankline>\n\nTwo.\n}\n",
         .after = "\\paginate{\nOne.\n\n\\blankline\n\n" BREAK "\n\n^Two.\n}\n"},
        /* It parts the text it stands in, no other. */
        {.what = BREAK,
         .where = LITRYN_GENERAL_BLOCK_BREAK,
         .outer = 1,
         .before = "\\paginate{\n\\table{\n  \\row{\\cell{A^} | B}\n}\n}\n"},
    };
    return cases_stand(cases, COUNT(cases), "breaks");
}

/* Where an empty paragraph can be put on a line with nothing on it, and where none is missing or
 * may be. */
static size_t empty_places(void)
{
    static const struct
    {
        const char *text;
        bool empty;
    } cases[] = {
        {"\\paginate{^}\n", true},
        {"\\paginate{\n^\n}\n", true},
        {"\\paginate{\nOne.\n\n^\n\nTwo.\n}\n", true},
        {"\\paginate{\nOne.\n  ^  \nTwo.\n}\n", true},
        {"\\paginate{\nOne.\n^\n}\n", true},
        {"\\paginate{\nOne.\n^}\n", true},
        {"\\paginate{\r\nOne.\r\n^\r\nTwo.\r\n}\r\n", true},
        {"\\paginate{\n\\quote{One.\n^\n}\n}\n", true},
        {"\\paginate{\n\\list{\n  \\item{One.\n\n    ^\n  }\n}\n}\n", true},
        {"\\page{\n  \\frame(width: 5cm){\n    ^\n  }\n}\n", true},
        {"\\paginate(header: {^}){\nOne.\n}\n", true},
        /* Text, a command or a comment stands on the line. */
        {"\\paginate{\n^One.\n}\n", false},
        {"\\paginate{\nOne.^\n}\n", false},
        {"\\paginate{\n  ^\\list{\n  \\item{One}\n}\n}\n", false},
        {"\\paginate{\n^\\blankline\n}\n", false},
        {"\\paginate{\nOne.\n\n-- ^\n\nTwo.\n}\n", false},
        {"\\paginate{\n^-- A comment.\n}\n", false},
        /* The construct with nothing in it is an empty paragraph. */
        {"\\paginate{\n\\quote{^}\n}\n", false},
        {"\\paginate{\n\\heading{^}\n}\n", false},
        {"\\paginate{\n\\list{\n  \\item{\n    ^\n  }\n}\n}\n", false},
        /* No paragraph stands there: among parts, in code, at the document's root. */
        {"\\paginate{\n\\list{\n  \\item{One}\n  ^\n}\n}\n", false},
        {"\\page{\n  ^\n}\n", false},
        {"\\paginate{\n\\verbatim{\na\n^\nb\n}\n}\n", false},
        {"\\paginate{\n\\table{\n  \\row{A\n^\n | B}\n}\n}\n", false},
        {"\n^\n\\paginate{\nOne.\n}\n", false},
    };

    size_t failed = 0;
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        char text[TEXT_ROOM];
        size_t ends[2];
        parsed p;
        bool empty = false;
        unmarked(cases[i].text, text, ends);
        CHECK(parsed_open(text, &p));
        CHECK(litryn_general_edit_empty_place(p.source, 1, p.syntax, ends[0], &empty) == LITRYN_OK);
        if (empty != cases[i].empty)
        {
            fprintf(stderr, "of %s\nsaid %s\n", cases[i].text, empty ? "empty" : "not empty");
            ++failed;
        }
        parsed_close(&p);
    }
    printf("%s %zu of %zu lines with nothing on them\n", failed ? "FAIL" : "PASS",
           failed ? failed : COUNT(cases), COUNT(cases));
    return failed;
}

int main(void)
{
    const size_t failed =
        after_the_paragraph() + which_body() + titles() + breaks() + empty_places();
    CHECK(!failed);
    return EXIT_SUCCESS;
}
