/* Books (LANGUAGE §7, Includes): \include splices a project file's producers, stories and
 * declarations into one graph while each file keeps its own Source. The book and the same
 * text written in one file compose alike; a problem in an included file is located at its
 * \include with that file's own line and column; the main session edits only by Source. */
#include "editor_session.h"
#include "library.h"
#include "native_publication.h"
#include "session_problems.h"
#include "test.h"
#include "test_live_native.h"
#include "test_png_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The room these tests give a name or `#N` they write. */
enum
{
    KEY = 64
};

static const char chapter_one[] = "\\paginate(river){\n"
                                  "\\heading(weir, level: 1){The weir}\n"
                                  "\n"
                                  "Below the weir the river widens.\n"
                                  "}\n";
static const char chapter_two[] = "\\paginate(estuary){\n"
                                  "\\heading(tide, level: 1){The tide}\n"
                                  "\n"
                                  "Twice a day the tide comes up.\n"
                                  "}\n";
static const char main_file[] =
    "\\style(for: \\heading(level: 1), numbering: \"{n}\", break-before: page)\n"
    "\\paginate(opening){\n"
    "\\heading(intro, level: 1){Opening}\n"
    "\n"
    "The weir is chapter \\ref(weir) on page \\ref(weir, show: page).\n"
    "\n"
    "\\contents(depth: 1, page-numbers: true)\n"
    "}\n"
    "\n"
    "\\include(\"ch/one.litryn\")\n"
    "\\include(\"ch/two.litryn\")\n";

static litryn_result open_book(const char *source, const char *one, const char *two,
                               test_allocator_state *memory, litryn_editor_session **out)
{
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create_with_files(
        test_allocator_make(memory), 42, &policy, source, strlen(source), NULL, 0, NULL, out);
    if (r == LITRYN_OK && one)
    {
        r = litryn_editor_session_library_supply(*out, "ch/one.litryn", one, strlen(one));
    }
    if (r == LITRYN_OK && two)
    {
        r = litryn_editor_session_library_supply(*out, "ch/two.litryn", two, strlen(two));
    }
    return r;
}

/* A chapter's session within its book: the chapter's bytes as its Source, the main file and the
 * other chapter from the project. */
static litryn_result open_within(const char *main, const char *own, test_allocator_state *memory,
                                 litryn_editor_session **out)
{
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create_with_files(
        test_allocator_make(memory), 43, &policy, own, strlen(own), NULL, 0, NULL, out);
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_library_supply(*out, "book.litryn", main, strlen(main));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_library_supply(*out, "ch/two.litryn", chapter_two,
                                                 strlen(chapter_two));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_book_context(*out, "book.litryn", "ch/one.litryn");
    }
    return r;
}

static size_t page_count(litryn_editor_session *s, size_t *stories, unsigned *included)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view = {0};
    size_t pages = SIZE_MAX;
    if (litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
            LITRYN_OK &&
        graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        pages = view.page_count;
        *stories = view.story_count;
        *included = 0;
        for (size_t i = 0; i < view.story_count; ++i)
        {
            /* Each story's origins are in its own file: entry 0 the main file. */
            *included |=
                1u << litryn_publishing_story_at(graph.result, i).definition->whole.source_entry;
        }
    }
    litryn_publishing_report_destroy(&graph);
    return pages;
}

/* The chapter's call and the frame text in the main file overlap by
 * byte offset. Only a use in the same file can be nested in that text. */
static bool chapter_uses_artwork(void)
{
    static const char root[] =
        "\\artwork(badge){\\frame(box, width: 3in, height: 1in){A blue badge on the water}}\n"
        "\\include(\"ch/one.litryn\")\n";
    static const char chapter[] =
        "\\paginate(chapter){The ferry passed the high branch of the river \\badge today.}";
    const size_t at = (size_t)(strstr(chapter, "\\badge") - chapter);
    CHECK(at > (size_t)(strstr(root, "A blue badge") - root) &&
          at < (size_t)(strstr(root, "water") - root));
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(open_book(root, chapter, NULL, &memory, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    size_t stories = 0;
    unsigned entries = 0;
    CHECK(page_count(s, &stories, &entries) == 1 && stories == 2 && entries == 3u);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A page written in a text follows the page that holds the last line before it (LANGUAGE §4
 * rule 3), a line of its own words, of a contents or of what Lua makes, whichever file of a book
 * the text is in and wherever a footnote or an endnote of it stands. */
static bool written_page_follows_its_line(void)
{
    static const struct
    {
        const char *text;
        size_t at, pages;
    } cases[] = {
        {"\\style(apart, break-before: page)\n"
         "\\paginate(text){\nBefore it.\n\n\\block(style: apart){One}\n\n"
         "\\block(style: apart){Two}\n\n\\page(plate)\n\nAfter it.\n}\n",
         3, 4},
        {"\\style(apart, break-before: page)\n"
         "\\command(report, returns: blocks){\n"
         "  return doc.content({doc.block{style = 'apart', body = 'One'},\n"
         "                      doc.block{style = 'apart', body = 'Two'}})\n}\n"
         "\\paginate(text){\nBefore it.\n\n\\report\n\n\\page(plate)\n\nAfter it.\n}\n",
         3, 4},
        {"\\style(apart, break-before: page)\n"
         "\\paginate(text){\nBefore it.\\footnote{A note.}\n\n\\block(style: apart){One}\n\n"
         "\\block(style: apart){Two}\n\n\\page(plate)\n\nAfter it.\n}\n",
         3, 4},
        /* An object on a line of its own, for which the page before it has no room. */
        {"\\paginate(text, width: 5in, height: 5in, margin: 0.5in){\nOne.\n\nTwo.\n\nThree.\n\n"
         "\\rectangle(anchor: above, width: 1in, height: 3.5in)\n\n\\page(plate)\n\nAfter it.\n}\n",
         2, 3},
        /* A line of each entry's height, of which a page holds two. */
        {"\\style(for: \\contents(level: 1), leading: 3in)\n"
         "\\paginate(text, width: 5in, height: 5in, margin: 0.5in){\n\\contents\n\n"
         "\\page(plate)\n\n\\heading(a){One}\n\n\\heading(b){Two}\n\n\\heading(c){Three}\n}\n",
         2, 3},
        /* Endnotes stand where they are collected, behind the page written before that, and so does
         * what the call that collects them makes after them. */
        {"\\style(apart, break-before: page)\n"
         "\\command(back, returns: blocks){\n"
         "  return doc.content{doc.block{style = 'apart', body = 'Notes'}, doc.endnotes()}\n}\n"
         "\\paginate(text){\nBefore it.\\endnote{A note.}\n\n\\page(plate)\n\nAfter it.\n\n"
         "\\back\n}\n",
         1, 3},
        {"\\style(apart, break-before: page)\n"
         "\\command(back, returns: blocks){\n"
         "  return doc.content{doc.endnotes(), doc.block{style = 'apart', body = 'Later'}}\n}\n"
         "\\paginate(text){\nBefore it.\\endnote{A note.}\n\n\\page(plate)\n\nAfter it.\n\n"
         "\\back\n}\n",
         1, 3},
        {"\\style(for: \\heading(level: 2), break-before: page)\n"
         "\\command(back, returns: blocks){\n"
         "  return doc.content{doc.endnotes(), doc.heading{level = 2, body = 'Later'}}\n}\n"
         "\\paginate(text){\nBefore it.\\endnote{A note.}\n\n\\page(plate)\n\nAfter it.\n\n"
         "\\back\n}\n",
         1, 3},
    };

    for (size_t i = 0; i < 2 * sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const bool in_book = i % 2 != 0;
        const char *const text = cases[i / 2].text;
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(open_book(in_book ? "\\include(\"ch/one.litryn\")\n" : text, in_book ? text : NULL,
                        NULL, &memory, &s) == LITRYN_OK);
        const litryn_editor_command trust = {.sequence = 1,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = LITRYN_EDITOR_TRUST};
        litryn_editor_receipt granted;
        litryn_live_report report;
        CHECK(litryn_editor_session_execute(s, &trust, &granted) == LITRYN_OK &&
              litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        litryn_publishing_report graph = {0};
        litryn_publishing_view view = {0};
        CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision,
                                               &graph) == LITRYN_OK &&
              graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        if (view.insertion_count != 1 || view.insertions[0] != cases[i / 2].at ||
            view.page_count != cases[i / 2].pages)
        {
            fprintf(stderr, "case %zu%s: page %zu of %zu, not %zu of %zu\n", i / 2,
                    in_book ? " in a book" : "", view.insertion_count ? view.insertions[0] : 0,
                    view.page_count, cases[i / 2].at, cases[i / 2].pages);
            return false;
        }
        litryn_publishing_report_destroy(&graph);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool composes_as_one_file(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *book = NULL;
    CHECK(open_book(main_file, chapter_one, chapter_two, &memory, &book) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(book, &report) == LITRYN_OK);
    CHECK(report.status == LITRYN_OK);
    size_t stories = 0;
    unsigned entries = 0;
    const size_t pages = page_count(book, &stories, &entries);
    CHECK(pages == 3 && stories == 3 && entries == 7u);

    /* The oracle: the same text in one file. */
    char inlined[2048];
    const char *at = strstr(main_file, "\\include");
    CHECK(at != NULL);
    CHECK(snprintf(inlined, sizeof(inlined), "%.*s%s%s", (int)(at - main_file), main_file,
                   chapter_one, chapter_two) < (int)sizeof(inlined));
    litryn_editor_session *one = NULL;
    CHECK(open_book(inlined, NULL, NULL, &memory, &one) == LITRYN_OK);
    litryn_live_report alone;
    CHECK(litryn_editor_session_prepare(one, &alone) == LITRYN_OK && alone.status == LITRYN_OK);
    size_t alone_stories = 0;
    unsigned alone_entries = 0;
    CHECK(page_count(one, &alone_stories, &alone_entries) == pages && alone_stories == stories &&
          alone_entries == 1u);
    litryn_editor_session_destroy(one);

    /* Its included files are listed. */
    litryn_vector state = {0};
    CHECK(litryn_editor_session_library_state(book, litryn_editor_session_state(book).revision,
                                              true, 65536, &state) == LITRYN_OK);
    CHECK(state.length && strstr((const char *)state.data,
                                 "\"includes\":[{\"path\":\"ch/one.litryn\",\"status\":\"ready\"},"
                                 "{\"path\":\"ch/two.litryn\",\"status\":\"ready\"}]") != NULL);
    litryn_vector_destroy(&state);
    const litryn_u64 revision = litryn_editor_session_state(book).revision;
    litryn_editor_receipt receipt;
    /* A Source edit of the main file commits, and the book composes again; Undo restores it. */
    const size_t opening = (size_t)(strstr(main_file, "Opening") - main_file);
    const litryn_editor_source_change change = {opening, opening, "The ", 4};
    litryn_editor_command source = {.sequence = 3,
                                    .revision = revision,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
    CHECK(litryn_editor_session_execute(book, &source, &receipt) == LITRYN_OK);
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(book, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(page_count(book, &stories, &entries) == pages && entries == 7u);
    litryn_editor_command undo = {.sequence = 4,
                                  .revision = litryn_editor_session_state(book).revision,
                                  .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(book, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);

    /* New bytes for a chapter recompose the book from them. */
    const char longer[] = "\\paginate(river){\n"
                          "\\heading(weir, level: 1){The weir}\n"
                          "\n"
                          "Below the weir.\n"
                          "\n"
                          "\\heading(ford, level: 1){The ford}\n"
                          "\n"
                          "A ford.\n"
                          "}\n";
    CHECK(litryn_editor_session_library_supply(book, "ch/one.litryn", longer, strlen(longer)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(book, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(page_count(book, &stories, &entries) == pages + 1);
    litryn_editor_session_destroy(book);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A refusal of the book, or a problem standing in, located at the \include in the main file. */
static bool located(const char *source, const char *one, const char *included, size_t line,
                    size_t column)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(source, one, chapter_two, &memory, &s) == LITRYN_OK);
    /* Granted, so a chapter's Lua reaches the graph's refusal (one grant covers the book). */
    litryn_editor_command trust = {.sequence = 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt granted;
    CHECK(litryn_editor_session_execute(s, &trust, &granted) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    const char *at = strstr(source, "\\include(\"ch/one");
    const size_t length = strlen("\\include(\"ch/one.litryn\")");
    /* Every problem the wire lists stands in the main file's bytes. */
    litryn_editor_problem problems[16];
    const size_t count = litryn_editor_session_problems_from(s, 0, problems, 16);
    CHECK(count >= 1);
    bool listed = false;
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(problems[i].from <= problems[i].to && problems[i].to <= strlen(source));
        listed |= at && problems[i].from == (size_t)(at - source) &&
                  problems[i].to == problems[i].from + length;
    }
    for (size_t i = 0; !listed && i < count; ++i)
    {
        fprintf(stderr, "%s: problem %zu at %zu to %zu\n", one ? one : "(no file)",
                problems[i].code, problems[i].from, problems[i].to);
    }
    if (report.status == LITRYN_OK)
    {
        /* It stands in (LANGUAGE "Problems and their stand-ins"), listed at its \include. */
        CHECK(listed);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
        return true;
    }
    CHECK(report.native_has_origin);
    CHECK(at && report.native_origin_start == (size_t)(at - source) &&
          report.native_origin_length == length);
    if (included && (strcmp(report.included, included) || report.included_line != line ||
                     report.included_column != column))
    {
        fprintf(stderr, "included '%s' %zu:%zu hint %d\n", report.included, report.included_line,
                report.included_column, (int)report.publishing_hint);
    }
    if (included)
    {
        CHECK(!strcmp(report.included, included) && report.included_line == line &&
              report.included_column == column);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Whether the session's book composes, `hint` told at `start` and nothing else wrong in it, with
 * what is said of it `said` (NULL: nothing). */
static bool left_out_at(litryn_editor_session *s, litryn_publishing_hint hint, size_t start,
                        const char *said)
{
    litryn_live_report report;
    litryn_editor_problem told[4];
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    size_t count = litryn_editor_session_problems_from(s, 0, told, 4);
    while (count > 1 && told[count - 1].code >= LITRYN_PUBLISHING_WARNING_BASE)
    {
        --count; /* A warning is nothing wrong. */
    }
    const bool same =
        count == 1 && told[0].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint &&
        told[0].from == start && !strcmp(told[0].said ? told[0].said : "", said ? said : "");
    if (report.status != LITRYN_OK || !same)
    {
        fprintf(stderr, "status %d hint %d, %zu problems, the first %zu at %zu: %s\n",
                (int)report.status, (int)report.publishing_hint, count, count ? told[0].code : 0,
                count ? told[0].from : 0, count && told[0].said ? told[0].said : "");
    }
    CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY && same);
    return true;
}

/* An \include that takes no file in costs itself alone: the rest of the book stands. */
static bool costs_itself(const char *include, litryn_publishing_hint hint, size_t at)
{
    char source[256];
    const int written = snprintf(source, sizeof(source),
                                 "\\include(\"ch/one.litryn\")\n%s\n\\paginate(z){Z.}\n", include);
    CHECK(written > 0 && (size_t)written < sizeof(source));
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(source, "\\paginate(river){River.}\n", NULL, &memory, &s) == LITRYN_OK);
    CHECK(left_out_at(s, hint, strlen("\\include(\"ch/one.litryn\")\n") + at, NULL));
    size_t stories = 0;
    unsigned entries = 0;
    CHECK(page_count(s, &stories, &entries) == 2 && stories == 2 && entries == 3u);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool wrong_includes_cost_themselves(void)
{
    CHECK(costs_itself("\\include(\"ch/none.litryn\")", LITRYN_PUBLISHING_HINT_FILE_MISSING, 0));
    CHECK(costs_itself("\\include(\"ch/one.litryn\")", LITRYN_PUBLISHING_HINT_INCLUDE_REPEATED, 0));
    CHECK(costs_itself("\\include(\"../one.litryn\")", LITRYN_PUBLISHING_HINT_LIBRARY_PATH, 0));
    CHECK(
        costs_itself("\\include(\"ch/two.litryn\", x: 1)", LITRYN_PUBLISHING_HINT_INCLUDE_FORM, 0));
    /* Any body is one it does not take, an empty one too (LANGUAGE §12 "Tokens"). */
    CHECK(costs_itself("\\include(\"ch/two.litryn\"){x}", LITRYN_PUBLISHING_HINT_INCLUDE_FORM, 0));
    CHECK(costs_itself("\\include(\"ch/two.litryn\"){}", LITRYN_PUBLISHING_HINT_INCLUDE_FORM, 0));
    CHECK(costs_itself("\\include(5)", LITRYN_PUBLISHING_HINT_INCLUDE_FORM, 0));
    CHECK(costs_itself("\\include(\"a\xe9.litryn\")", LITRYN_PUBLISHING_HINT_MALFORMED_TEXT, 11));
    puts("PASS an \\include that takes no file in is left out and told, and the book stands");
    return true;
}

/* A file with nothing in it, or with syntax that does not read, is included as the same text in
 * the main file would stand. */
static bool broken_files_are_included(void)
{
    static const struct
    {
        const char *text;
        size_t stories, problems;
    } cases[] = {{"", 1, 0},
                 {"\n", 1, 0},
                 {"\\paginate(river){A \\emph{b\n\nC.}\n", 2, 1},
                 {"\\style(odd, leading: )\n\\paginate(river){River.}\n", 2, 1}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        static const char main[] = "\\include(\"ch/one.litryn\")\n\\paginate(z){Z.}\n";
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(open_book(main, cases[i].text, NULL, &memory, &s) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        size_t stories = 0;
        unsigned entries = 0;
        CHECK(page_count(s, &stories, &entries) == cases[i].stories && stories == cases[i].stories);
        litryn_editor_problem told[4];
        const size_t count = litryn_editor_session_problems_from(s, 0, told, 4);
        if (count != cases[i].problems || (count && told[0].from))
        {
            fprintf(stderr, "case %zu: %zu problems, the first %zu at %zu\n", i, count,
                    count ? told[0].code : 0, count ? told[0].from : 0);
        }
        CHECK(count == cases[i].problems && (!count || !told[0].from));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS an empty file and one whose syntax does not read are included as they are");
    return true;
}

static bool refusals_are_located(void)
{
    /* The file is missing. */
    CHECK(located(main_file, NULL, NULL, 0, 0));
    /* A duplicate id in the included file, at its own line and column. */
    CHECK(located(main_file,
                  "\\paginate(river){A}\n"
                  "\\paginate(opening){B}\n",
                  "ch/one.litryn", 2, 10));
    /* \document belongs to the main file. */
    CHECK(
        located(main_file, "\\paginate(river){A}\n\\document(size: a5)\n", "ch/one.litryn", 2, 1));
    /* Lua in a chapter is admitted (one grant covers the book); a \\lua not at its root stands in
     * its own file. */
    CHECK(located(main_file, "\\paginate(river){A \\lua{x = 1}}\n", "ch/one.litryn", 1, 20));
    CHECK(located(main_file, "\\paginate(river){A \\emph{\\block{b}}}\n", "ch/one.litryn", 1, 26));
    /* A setup that does not compile, at its \\lua; a command failing at run time, at the call. */
    CHECK(located(main_file, "\\paginate(river){A}\n\n\\lua{x = = 1}\n", "ch/one.litryn", 3, 1));
    CHECK(located(main_file, "\\paginate(river){A \\bad.}\n\\command(bad){ return nope() }\n",
                  "ch/one.litryn", 1, 20));
    /* Root text has no owner in an included file either. */
    CHECK(located(main_file, "\\paginate(river){A}\n\nLoose text\n", "ch/one.litryn", 3, 1));
    /* Its own syntax problem. */
    CHECK(located(main_file, "\\paginate(river){\\heading(level: 1{A}\n", NULL, 0, 0));
    return true;
}

/* An included file's \\document is left out, told at its \\include (3125): the book is set as the
 * main file's says, which may stand after it, or as no document's does. */
static bool included_document_left_out(void)
{
    static const char *const own[] = {"\\document(size: a5)\n", ""};
    for (size_t n = 0; n < 4; ++n)
    {
        char text[256];
        const int written = snprintf(text, sizeof(text), "%s\\include(\"ch/one.litryn\")\n%s",
                                     n % 2 ? "" : own[n / 2], n % 2 ? own[n / 2] : "");
        CHECK(written > 0 && (size_t)written < sizeof(text));
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(open_book(text, "\\document(size: a6)\n\\paginate(river){A}\n", NULL, &memory, &s) ==
              LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_problem problems[4];
        const size_t count = litryn_editor_session_problems_from(s, 0, problems, 4);
        CHECK(count == 1 && problems[0].code == 3125 &&
              problems[0].from == (size_t)(strstr(text, "\\include") - text));
        litryn_live_snapshot shown;
        litryn_inspection_view pages;
        litryn_inspection_work work;
        CHECK(litryn_editor_session_snapshot(s, &shown) == LITRYN_OK && shown.inspection &&
              litryn_native_inspection_get(shown.inspection, &pages, &work) == LITRYN_OK &&
              pages.pages == 1);
        const litryn_i64 width = pages.page_boxes[0].paper_width;
        static litryn_i64 widths[2];
        widths[n / 2] = n % 2 ? widths[n / 2] : width;
        CHECK(width == widths[n / 2] && (n < 2 || widths[0] != widths[1]));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS an included file's \\document is left out and told, and the main file's holds");
    return true;
}

/* Facts of a session's current publication. Needs trust (no Lua runs here). */
static bool facts_of(litryn_editor_session *s, litryn_vector *out)
{
    /* Each grant is a new request, never a replay of an earlier one. */
    litryn_editor_command trust = {.sequence = litryn_editor_session_sequence(s) + 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    if (!litryn_editor_session_trusted(s))
    {
        CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK);
    }
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    if (report.status != LITRYN_OK)
    {
        fprintf(stderr, "facts: status %d phase %d hint %d document %d at %zu '%s' %zu:%zu\n",
                (int)report.status, (int)report.phase, (int)report.publishing_hint,
                (int)report.document.outcome, report.native_origin_start, report.included,
                report.included_line, report.included_column);
    }
    CHECK(report.status == LITRYN_OK);
    CHECK(litryn_editor_session_facts(s, report.revision, report.publication, 16 * 1024 * 1024,
                                      out) == LITRYN_OK);
    return true;
}

/* The listing holds before any prepare; a chapter replaced by bytes of the same
 * length composes as a cold session over those bytes; a refusal inside a chapter is listed with
 * its line and column; a chapter's \use of a Lua library needs the grant. */
static bool book_state_holds(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(main_file, chapter_one, chapter_two, &memory, &s) == LITRYN_OK);
    /* Same length: "widens" for "narrow". */
    litryn_vector before = {0};
    CHECK(facts_of(s, &before));
    litryn_live_report adopted;
    CHECK(litryn_editor_session_prepare(s, &adopted) == LITRYN_OK && adopted.status == LITRYN_OK);
    char same[sizeof(chapter_one)];
    memcpy(same, chapter_one, sizeof(chapter_one));
    char *word = strstr(same, "widens");
    CHECK(word != NULL);
    memcpy(word, "narrow", 6);
    CHECK(litryn_editor_session_library_supply(s, "ch/one.litryn", same, strlen(same)) ==
          LITRYN_OK);
    /* The publication adopted before the new bytes is no longer queried. */
    litryn_vector stale = {0};
    CHECK(litryn_editor_session_facts(s, adopted.revision, adopted.publication, 16 * 1024 * 1024,
                                      &stale) != LITRYN_OK);
    litryn_vector_destroy(&stale);
    litryn_vector warm = {0};
    CHECK(facts_of(s, &warm));
    litryn_editor_session *cold = NULL;
    CHECK(open_book(main_file, same, chapter_two, &memory, &cold) == LITRYN_OK);
    litryn_vector expected = {0};
    CHECK(facts_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    CHECK(before.length != warm.length || memcmp(before.data, warm.data, warm.length));
    litryn_vector_destroy(&before);
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);

    /* A duplicate id inside a chapter stands in, the later id left out: the chapter is ready and
     * the session lists the one problem. */
    const char duplicate[] = "\\paginate(river){A}\n\\paginate(opening){B}\n";
    CHECK(litryn_editor_session_library_supply(s, "ch/one.litryn", duplicate, strlen(duplicate)) ==
          LITRYN_OK);
    litryn_vector state = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              65536, &state) == LITRYN_OK);
    CHECK(strstr((const char *)state.data, "{\"path\":\"ch/one.litryn\",\"status\":\"ready\"}") !=
          NULL);
    litryn_vector_destroy(&state);
    {
        litryn_live_report standing;
        CHECK(litryn_editor_session_prepare(s, &standing) == LITRYN_OK &&
              standing.status == LITRYN_OK);
        litryn_editor_problem listed[4];
        const size_t count = litryn_editor_session_problems_from(s, 0, listed, 4);
        size_t ids = 0;
        for (size_t i = 0; i < count && i < 4; ++i)
        {
            ids += listed[i].code == 3000 + LITRYN_PUBLISHING_HINT_ELEMENT_ID;
        }
        CHECK(ids == 1);
    }
    litryn_editor_session_destroy(s);

    /* Only the chapter uses a library holding Lua: the book still needs the grant. */
    const char lua_library[] = "\\command(note){ return doc.text('n') }\n";
    const char using_chapter[] = "\\use(house, file: \"lib/house.litryn\")\n"
                                 "\\paginate(river){A \\house.note}\n";
    CHECK(open_book(main_file, using_chapter, chapter_two, &memory, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "lib/house.litryn", lua_library,
                                               strlen(lua_library)) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A chapter longer than the main file (each origin read in its own file, never at the main
 * file's offsets): its paragraph breaks, a heading, a note, a table and a verbatim block compose as
 * the same text in one file does; a Source edit of the main file then equals a cold session over
 * the edited bytes. */
static bool long_chapter_composes(void)
{
    static const char short_main[] =
        "\\paginate(opening){Opening.}\n\\include(\"ch/one.litryn\")\n";
    static const char long_chapter[] =
        "\\let(gap: 4mm)\n"
        "\\paginate(river){\n"
        "\\heading(weir, level: 1){The weir}\n"
        "\n"
        "Below the weir the river widens into a pool, far longer than the main file is.\n"
        "\n"
        "A note\\footnote{Under the bridge.} and a table\n"
        "\\table{\\row{a | b}}\n"
        "between paragraphs.\n"
        "\n"
        "\\verbatim{x = 1}\n"
        "\n"
        "The end, past every byte of the main file.\n"
        "}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *book = NULL;
    CHECK(open_book(short_main, long_chapter, NULL, &memory, &book) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(book, &report) == LITRYN_OK && report.status == LITRYN_OK);
    size_t stories = 0;
    unsigned entries = 0;
    const size_t pages = page_count(book, &stories, &entries);
    CHECK(pages != SIZE_MAX && stories == 2 && entries == 3u);
    char inlined[1024];
    CHECK(snprintf(inlined, sizeof(inlined), "\\paginate(opening){Opening.}\n%s", long_chapter) <
          (int)sizeof(inlined));
    litryn_editor_session *one = NULL;
    CHECK(open_book(inlined, NULL, NULL, &memory, &one) == LITRYN_OK);
    litryn_live_report alone;
    CHECK(litryn_editor_session_prepare(one, &alone) == LITRYN_OK && alone.status == LITRYN_OK);
    size_t alone_stories = 0;
    unsigned alone_entries = 0;
    CHECK(page_count(one, &alone_stories, &alone_entries) == pages && alone_stories == stories);
    litryn_editor_session_destroy(one);

    /* An edit of the main file: warm equals cold. */
    const size_t at = (size_t)(strstr(short_main, "Opening") - short_main);
    const litryn_editor_source_change change = {at, at, "The ", 4};
    litryn_editor_command edit = {.sequence = 1,
                                  .revision = litryn_editor_session_state(book).revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(book, &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    litryn_vector warm = {0};
    CHECK(facts_of(book, &warm));
    char edited[sizeof(short_main) + 4];
    CHECK(snprintf(edited, sizeof(edited), "%.*sThe %s", (int)at, short_main, short_main + at) <
          (int)sizeof(edited));
    litryn_editor_session *cold = NULL;
    CHECK(open_book(edited, long_chapter, NULL, &memory, &cold) == LITRYN_OK);
    litryn_vector expected = {0};
    CHECK(facts_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(book);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a chapter longer than the main file composes as one file does; main edits warm "
         "equal cold");
    return true;
}

/* The stories of a session's graph in order, "id@entry id@entry ...". */
static bool story_order(litryn_editor_session *s, char *out, size_t capacity)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view = {0};
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    size_t used = 0;
    out[0] = 0;
    for (size_t i = 0; i < view.single_story_count && used < capacity; ++i)
    {
        const int n = snprintf(out + used, capacity - used, "%s%s@%u", i ? " " : "",
                               view.stories[i].id, (unsigned)view.stories[i].whole.source_entry);
        used += n > 0 ? (size_t)n : 0;
    }
    litryn_publishing_report_destroy(&graph);
    return used < capacity;
}

/* (12): an included file includes in turn, depth first in reading order; a cycle is
 * told with its chain, a file twice anywhere in the book at the second, past the bound at the
 * bound, each left out; a problem in a nested file stands at the main file's \include leading
 * there. */
static bool nested_includes(void)
{
    static const char main[] = "\\paginate(opening){Opening.}\n\\include(\"ch/one.litryn\")\n";
    static const char one[] = "\\paginate(river){River.}\n"
                              "\\include(\"ch/two.litryn\")\n"
                              "\\paginate(after){After.}\n";
    static const char two[] = "\\paginate(estuary){Estuary.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(main, one, two, &memory, &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    char order[256];
    CHECK(story_order(s, order, sizeof(order)));
    CHECK(!strcmp(order, "opening@0 river@1 estuary@2 after@1"));
    litryn_vector state = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              65536, &state) == LITRYN_OK);
    CHECK(strstr((const char *)state.data,
                 "{\"path\":\"ch/two.litryn\",\"status\":\"ready\",\"via\":\"ch/one.litryn\"}"));
    litryn_vector_destroy(&state);
    /* The same text in one file: the same pages, the same stories in the same order. */
    {
        litryn_editor_session *inlined = NULL;
        CHECK(open_book("\\paginate(opening){Opening.}\n\\paginate(river){River.}\n"
                        "\\paginate(estuary){Estuary.}\n\\paginate(after){After.}\n",
                        NULL, NULL, &memory, &inlined) == LITRYN_OK);
        litryn_vector a = {0}, b = {0};
        CHECK(litryn_editor_session_prepare(inlined, &report) == LITRYN_OK);
        size_t stories = 0, alone = 0;
        unsigned entries = 0;
        CHECK(page_count(inlined, &alone, &entries) == page_count(s, &stories, &entries) &&
              stories == alone && stories == 4);
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
        litryn_editor_session_destroy(inlined);
    }
    /* A cycle: two includes one, which includes two. */
    static const char back[] = "\\paginate(estuary){Estuary.}\n\\include(\"ch/one.litryn\")\n";
    CHECK(litryn_editor_session_library_supply(s, "ch/two.litryn", back, strlen(back)) ==
          LITRYN_OK);
    const size_t at = (size_t)(strstr(main, "\\include") - main);
    CHECK(left_out_at(s, LITRYN_PUBLISHING_HINT_INCLUDE_CYCLE, at,
                      "the main file > ch/one.litryn > ch/two.litryn > ch/one.litryn"));
    CHECK(story_order(s, order, sizeof(order)));
    CHECK(!strcmp(order, "opening@0 river@1 estuary@2 after@1"));
    state = (litryn_vector){0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              65536, &state) == LITRYN_OK);
    CHECK(strstr((const char *)state.data,
                 "\"chain\":\"the main file > ch/one.litryn > ch/two.litryn > ch/one.litryn\""));
    litryn_vector_destroy(&state);
    /* A nested file's own problem (a duplicate id, its id left out) is listed at the main file's
     * \include. */
    static const char clash[] = "\\paginate(river){Again.}\n";
    CHECK(litryn_editor_session_library_supply(s, "ch/two.litryn", clash, strlen(clash)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    {
        litryn_editor_problem listed;
        CHECK(litryn_editor_session_problems_from(s, 0, &listed, 1) == 1 &&
              listed.code == 3000 + LITRYN_PUBLISHING_HINT_ELEMENT_ID && listed.from <= at &&
              at < listed.to);
    }
    litryn_editor_session_destroy(s);
    /* Twice in the book: the main file includes two after one did. */
    static const char both[] = "\\paginate(opening){Opening.}\n\\include(\"ch/"
                               "one.litryn\")\n\\include(\"ch/two.litryn\")\n";
    CHECK(open_book(both, one, two, &memory, &s) == LITRYN_OK);
    CHECK(left_out_at(s, LITRYN_PUBLISHING_HINT_INCLUDE_REPEATED,
                      (size_t)(strstr(both, "\\include(\"ch/two") - both), NULL));
    litryn_editor_session_destroy(s);
    /* Seventeen files deep: past the bound, at the main file's \include, in the 16th file. */
    CHECK(open_book(main, NULL, NULL, &memory, &s) == LITRYN_OK);
    for (size_t depth = 0; depth < 17; ++depth)
    {
        char path[32], bytes[128];
        (void)snprintf(path, sizeof(path), depth ? "ch/d%zu.litryn" : "ch/one.litryn", depth);
        (void)snprintf(bytes, sizeof(bytes),
                       "\\paginate(p%zu){P.}\n\\include(\"ch/d%zu.litryn\")\n", depth, depth + 1);
        CHECK(litryn_editor_session_library_supply(s, path, bytes, strlen(bytes)) == LITRYN_OK);
    }
    CHECK(left_out_at(s, LITRYN_PUBLISHING_HINT_INCLUDE_LIMIT, at, NULL));
    size_t stories = 0;
    unsigned entries = 0;
    CHECK(page_count(s, &stories, &entries) == 17 && stories == 17);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS nested includes compose in reading order; a cycle, a file twice and the depth "
         "bound are left out and told");
    return true;
}

/* What refuses a book is listed with what is written wrong in its text, and not with what its last
 * pages told of it; those tell it again once it composes. */
static bool refusal_among_problems(void)
{
    static const char own[] = "\\style(unused, leading: 15pt)\n"
                              "\\paginate(opening){Opening \\strong(:){x}, \\ref(nowhere).}\n";
    static const char book[] = "\\include(\"ch/one.litryn\")\n";
    static const char without[] = "\\include(\"ch/two.litryn\")\n";
    const size_t written = (size_t)(strstr(own, "(:") - own);
    const unsigned missing = 2000u + (unsigned)LITRYN_SEMANTIC_MISSING_TARGET;
    const unsigned unused =
        LITRYN_PUBLISHING_WARNING_BASE + (unsigned)LITRYN_PUBLISHING_WARNING_UNUSED_STYLE;
    const unsigned detached =
        LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)LITRYN_PUBLISHING_HINT_BOOK_DETACHED;
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(open_within(book, own, &memory, &s) == LITRYN_OK);
    for (int time = 0; time < 2; ++time)
    {
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        /* Two of the option without a name, the reference and the warning. */
        CHECK(problems_told(s, 0, SIZE_MAX, NULL) == 4 && problems_told(s, 0, written, NULL) == 1 &&
              problems_told(s, 0, written + 1, NULL) == 1 &&
              problems_told(s, missing, SIZE_MAX, "nowhere") == 1 &&
              problems_told(s, unused, 0, NULL) && !problems_told(s, detached, SIZE_MAX, NULL));
        CHECK(litryn_editor_session_library_supply(s, "book.litryn", without, strlen(without)) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.status != LITRYN_OK &&
              report.publishing_hint == LITRYN_PUBLISHING_HINT_BOOK_DETACHED);
        CHECK(problems_told(s, 0, SIZE_MAX, NULL) == 3 && problems_told(s, 0, written, NULL) == 1 &&
              problems_told(s, 0, written + 1, NULL) == 1);
        litryn_editor_problem listed[4];
        CHECK(litryn_editor_session_problems_from(s, 0, listed, 4) == 3 &&
              listed[0].code == detached && listed[0].from == 0 &&
              listed[0].stands == LITRYN_PROBLEM_CLASS_DOCUMENT);
        CHECK(litryn_editor_session_library_supply(s, "book.litryn", book, strlen(book)) ==
              LITRYN_OK);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS what refuses a book is listed among its text's own problems, which tell the rest "
         "again once it composes");
    return true;
}

/* The book of (10): each kind of record in the main file and in the chapter. */
static const char edit_main[] =
    "\\style(lead, font-size: 11pt)\n"
    "\\page(cover, size: a6){\\frame(box, x: 10mm, y: 10mm, width: 40mm, "
    "height: 20mm){Cover}}\n"
    "\\paginate(opening){\n"
    "\\heading(intro, level: 1){Opening}\n"
    "\n"
    "Lead text.\n"
    "}\n"
    "\\include(\"ch/one.litryn\")\n";
static const char edit_chapter[] = "\\style(aside, font-size: 9pt)\n"
                                   "\\page(plate, size: a6){\\frame(plate-box, x: 10mm, y: 10mm, "
                                   "width: 40mm, height: 20mm){Plate}}\n"
                                   "\\paginate(river){\n"
                                   "\\heading(weir, level: 1){The weir}\n"
                                   "\n"
                                   "Below the weir.\n"
                                   "}\n";

/* Stops at the start of a story's text: one per story that has edit targets. */
static size_t story_starts(litryn_editor_session *s)
{
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (litryn_editor_session_prepare(s, &report) != LITRYN_OK || report.status != LITRYN_OK ||
        litryn_editor_session_snapshot(s, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    size_t starts = 0;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        starts += litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                      LITRYN_OK &&
                  stop.logical == 0 && !stop.after;
    }
    return starts;
}

/* Types at the first edit stop: the start of the first story with edit targets, after any
 * generated number. */
static bool type_first(litryn_editor_session *s, const char *text, litryn_u64 sequence)
{
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK &&
          litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) ==
                LITRYN_OK &&
            !stop.after)
        {
            const litryn_live_edit_target caret = {.epoch = snap.epoch,
                                                   .generation = snap.generation,
                                                   .revision = snap.revision,
                                                   .attempt = snap.attempt,
                                                   .publication = snap.publication,
                                                   .evaluation = geometry.identity.evaluation,
                                                   .resources = geometry.identity.resources,
                                                   .target = stop.target,
                                                   .anchor = i,
                                                   .focus = i};
            litryn_editor_command c = {.sequence = sequence,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                       .target = caret,
                                       .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                       .text = text,
                                       .length = strlen(text)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            return true;
        }
    }
    CHECK(false);
    return false;
}

/* The session's bytes and the chapter's, as the bank holds them. */
static bool bytes_are(litryn_editor_session *s, const char *main, const char *chapter)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length == strlen(main) && !memcmp(bytes, main, length));
    litryn_vector held = {0};
    litryn_live_resource file;
    CHECK(litryn_editor_session_library_get(s, 0, &held, &file) == LITRYN_OK); /* ch/one. */
    CHECK(held.length == strlen(chapter) && !memcmp(held.data, chapter, held.length));
    litryn_vector_destroy(&held);
    return true;
}

/* The pages as the session's PDF has them: every place, where the facts tell what there is. */
static bool pdf_of(litryn_editor_session *s, litryn_vector *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(litryn_editor_session_proof(s, report.revision, report.publication, true, SIZE_MAX,
                                      (size_t)1 << 30, true, out) == LITRYN_OK);
    return true;
}

static bool warm_equals_cold(litryn_editor_session *s, const char *chapter,
                             test_allocator_state *memory)
{
    litryn_vector warm = {0};
    CHECK(facts_of(s, &warm));
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    char source[4096];
    CHECK(length < sizeof(source));
    memcpy(source, bytes, length);
    source[length] = 0;
    litryn_editor_session *cold = NULL;
    CHECK(open_book(source, chapter, NULL, memory, &cold) == LITRYN_OK);
    litryn_vector expected = {0};
    CHECK(facts_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    CHECK(pdf_of(s, &warm) && pdf_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    return true;
}

/* (10): in a book's preview the main file's own records are edited, warm equal to cold, and a
 * record of the chapter refuses with `included`, every file unchanged. Text of the main file's
 * story has edit targets and the chapter's has none. */
static bool main_file_edits_in_book(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(edit_main, edit_chapter, NULL, &memory, &s) == LITRYN_OK);
    /* The same text in one file has a target at the start of each of the three stories. */
    {
        char inlined[2048];
        const char *at = strstr(edit_main, "\\include");
        CHECK(snprintf(inlined, sizeof(inlined), "%.*s%s", (int)(at - edit_main), edit_main,
                       edit_chapter) < (int)sizeof(inlined));
        litryn_editor_session *one = NULL;
        CHECK(open_book(inlined, NULL, NULL, &memory, &one) == LITRYN_OK);
        CHECK(story_starts(one) == 4);
        litryn_editor_session_destroy(one);
    }
    CHECK(story_starts(s) == 2); /* The cover's frame and the opening: the main file's. */
    litryn_u64 sequence = 100;
    {
        litryn_vector first = {0}; /* Grants trust at sequence 90, as facts_of does. */
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
    }

    typedef struct
    {
        litryn_editor_command_kind kind;
        const char *main_target, *chapter_target;
    } row;

    const row rows[] = {
        {LITRYN_EDITOR_STYLE_PROPERTY, "lead", "aside"},
        {LITRYN_EDITOR_STORY_COMPOSITION, "opening", "river"},
        {LITRYN_EDITOR_FRAME_GEOMETRY, "box", "plate-box"},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        for (int chapter = 1; chapter >= 0; --chapter)
        {
            const char *target = chapter ? rows[i].chapter_target : rows[i].main_target;
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = rows[i].kind};
            if (rows[i].kind == LITRYN_EDITOR_STYLE_PROPERTY)
            {
                c.style = target;
                c.property = (litryn_publishing_property_change){
                    .field = LITRYN_PRESENTATION_SIZE,
                    .size = {.absolute = {1, 6, false}, .em = {0, 1, false}}};
            }
            else
            {
                c.text = target;
                c.length = strlen(target);
                c.composition_field = LITRYN_COMPOSITION_COMPOSER;
                c.composition_amount = LITRYN_COMPOSER_LINE;
                c.frame_fields = 1u << LITRYN_PUBLISHING_WIDTH;
                c.frame_lengths[LITRYN_PUBLISHING_WIDTH] =
                    (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
            }
            size_t before_length = 0;
            const unsigned char *before_bytes = litryn_editor_session_bytes(s, &before_length);
            char before[4096];
            CHECK(before_length < sizeof(before));
            memcpy(before, before_bytes, before_length);
            before[before_length] = 0;
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            if (chapter)
            {
                CHECK(receipt.status != LITRYN_OK &&
                      receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                      !receipt.update.committed && bytes_are(s, before, edit_chapter));
            }
            else
            {
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                {
                    fprintf(stderr, "row %zu status %d refusal %d\n", i, (int)receipt.status,
                            (int)receipt.tree_refusal);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                CHECK(warm_equals_cold(s, edit_chapter, &memory));
            }
        }
    }
    /* Document identity writes the main file's \document; two keystrokes in its story. */
    litryn_editor_command identity = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                      .text = "A title",
                                      .length = 7};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &identity, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(type_first(s, "A", sequence++) && type_first(s, "B", sequence++));
    size_t length = 0;
    const unsigned char *held = litryn_editor_session_bytes(s, &length);
    char bytes[4096];
    CHECK(length < sizeof(bytes));
    memcpy(bytes, held, length);
    bytes[length] = 0;
    CHECK(strstr(bytes, "title: \"A title\"") && strstr(bytes, "BACover"));
    CHECK(warm_equals_cold(s, edit_chapter, &memory));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a book's main file is edited in its preview, warm equal to cold; the chapter's "
         "records refuse with included");
    return true;
}

/* A value of the main file that a chapter's style reads: a change to it is one to the chapter's
 * text, at whatever byte of its own file the chapter names it, also one that is within the value's
 * own declaration in the main file. The document names a style, so that the paragraph's setting is
 * kept until a value one of its styles reads has changed. */
static bool a_value_reaches_the_chapters(void)
{
    static const char head[] = "\\document(style: plain, language: \"en\")\n"
                               "\\let(wide: 20pt)\n\\include(\"ch/one.litryn\")\n";
    static const char text[] =
        "\\paginate(river){\\block(set){Rain on the river and on the road.}}\n";
    static const char reads[] =
        "\\style(set, start-indent: wide)\n\\style(plain, font-size: 12pt)\n";
    static const char *const widths[] = {"9pt", "30pt"};
    char main[256];
    CHECK(snprintf(main, sizeof(main), "%s%s", head, text) < (int)sizeof(main));
    const size_t at = (size_t)(strstr(main, "20pt") - main);
    const size_t from = (size_t)(strstr(main, "\\let") - main),
                 name = (size_t)(strstr(reads, "wide") - reads);
    CHECK(from >= name);
    /* The name from the declaration's first byte to past the value. */
    for (size_t pad = from - name; pad <= at - name + 1; ++pad)
    {
        char chapter[128];
        CHECK(pad + sizeof(reads) <= sizeof(chapter));
        memset(chapter, '\n', pad);
        memcpy(chapter + pad, reads, sizeof(reads));
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(open_book(main, chapter, NULL, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        size_t length = strlen("20pt");
        for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i)
        {
            const litryn_editor_source_change change = {at, at + length, widths[i],
                                                        strlen(widths[i])};
            const litryn_editor_command edit = {.sequence = litryn_editor_session_sequence(s) + 1,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                                .changes = &change,
                                                .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            length = strlen(widths[i]);
            CHECK(warm_equals_cold(s, chapter, &memory));
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS a value of the main file reaches the chapter's styles wherever they name it");
    return true;
}

/* I3 (2): every audited kind, both ways. Each file holds a record of each kind; a command on the
 * session's own record commits warm equal to cold, and on the other file's refuses `included` with
 * every file's bytes unchanged; in the chapter's session within its book the roles swap. */
static const char kinds_main[] =
    "\\let(rust: (r: 180, g: 80, b: 40))\n"
    "\\let(gutter: 4mm)\n"
    "\\style(lead, font-size: 11pt)\n"
    "\\style(for: \\heading(level: 1), numbering: \"{n}\")\n"
    "\\artwork(head){\\frame(hd, x: 1in, y: 0.2in, width: 2in, height: 0.3in){Head}}\n"
    "\\page(cover, size: a6){\\frame(box, x: 10mm, y: 10mm, width: 40mm, height: 20mm, "
    "columns: 2, gutter: gutter){Cover}\n"
    "\\frame(badge, x: 10mm, y: 40mm, width: 30mm, height: 10mm){Badge}\n"
    "\\rectangle(x: 1in, y: 3in, width: 1in, height: 1in, fill: (r: 1, g: 2, b: 3))\n"
    "\\frame(t1, x: 10mm, y: 100mm, width: 30mm, height: 8mm)\n"
    "\\frame(t2, x: 50mm, y: 100mm, width: 30mm, height: 8mm)}\n"
    "\\story(tale, through: [t1, t2]){Tale.}\n"
    "\\paginate(opening){\n"
    "\\heading(intro, level: 1){Opening}\n"
    "\n"
    "Lead text.\n"
    "\n"
    "\\figure(fa){\\group(width: 1in, height: 0.5in, alt: \"A\"){\\mark-a}\\caption{Fa.}}\n"
    "}\n"
    "\\include(\"ch/one.litryn\")\n"
    "\\artwork(mark-a){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: (r: 9, g: 9, "
    "b: 9))}\n";
static const char kinds_chapter[] =
    "\\let(gap: 2mm)\n"
    "\\style(aside, font-size: 9pt)\n"
    "\\style(for: \\heading(level: 2), numbering: \"{n}\")\n"
    "\\style(for: \\caption, label-separator: \": \")\n"
    "\\artwork(side){\\frame(sd, x: 1in, y: 0.2in, width: 2in, height: 0.3in){Side}}\n"
    "\\page(plate, size: a6){\\frame(plate-box, x: 10mm, y: 10mm, width: 40mm, height: 20mm, "
    "columns: 2, gutter: gap){Plate}\n"
    "\\frame(seal, x: 10mm, y: 40mm, width: 30mm, height: 10mm){Sigil}\n"
    "\\rectangle(x: 1in, y: 3in, width: 1in, height: 1in, fill: (r: 4, g: 5, b: 6))\n"
    "\\frame(c1, x: 10mm, y: 100mm, width: 30mm, height: 8mm)\n"
    "\\frame(c2, x: 50mm, y: 100mm, width: 30mm, height: 8mm)}\n"
    "\\story(saga, through: [c1, c2]){Saga.}\n"
    "\\paginate(river){\n"
    "\\heading(weir, level: 1){The weir}\n"
    "\n"
    "Below the weir.\n"
    "\n"
    "\\figure(fb){\\group(width: 1in, height: 0.5in, alt: \"B\"){\\mark-b}\\caption{Fb.}}\n"
    "}\n"
    "\\artwork(mark-b){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: (r: 9, g: 9, "
    "b: 9))}\n";

/* A session on a book of two files: the main file's, or `within` it the chapter's. */
static litryn_result two_files(bool within, const char *main, const char *chapter,
                               test_allocator_state *memory, litryn_editor_session **out)
{
    if (!within)
    {
        return open_book(main, chapter, NULL, memory, out);
    }
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create_with_files(
        test_allocator_make(memory), 44, &policy, chapter, strlen(chapter), NULL, 0, NULL, out);
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_library_supply(*out, "book.litryn", main, strlen(main));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_book_context(*out, "book.litryn", "ch/one.litryn");
    }
    return r;
}

static litryn_result kinds_session(bool within, test_allocator_state *memory,
                                   litryn_editor_session **out)
{
    return two_files(within, kinds_main, kinds_chapter, memory, out);
}

/* The session's own bytes, and the other file's as its bank holds them. */
static bool both_files(litryn_editor_session *s, bool within, char *own, char *other,
                       size_t capacity)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length < capacity);
    memcpy(own, bytes, length);
    own[length] = 0;
    litryn_vector held = {0};
    litryn_live_resource file;
    CHECK(litryn_editor_session_library_get(s, 0, &held, &file) == LITRYN_OK);
    CHECK(held.length < capacity);
    memcpy(other, held.data, held.length);
    other[held.length] = 0;
    litryn_vector_destroy(&held);
    (void)within;
    return true;
}

/* A cold session over the warm one's bytes, with the same font file when one was supplied: the
 * same facts. */
static bool kinds_cold_with(litryn_editor_session *s, bool within, test_allocator_state *memory,
                            const unsigned char *const *fonts, const size_t *lengths, size_t count)
{
    char own[8192];
    char other[8192];
    CHECK(both_files(s, within, own, other, sizeof(own)));
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), within ? 44 : 42,
                                                  &policy, own, strlen(own), NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, within ? "book.litryn" : "ch/one.litryn",
                                               other, strlen(other)) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        char path[48];
        snprintf(path, sizeof(path), "fonts/tinos-%zu.ttf", i);
        CHECK(litryn_editor_session_library_supply(cold, path, fonts[i], lengths[i]) == LITRYN_OK);
    }
    if (within)
    {
        CHECK(litryn_editor_session_book_context(cold, "book.litryn", "ch/one.litryn") ==
              LITRYN_OK);
    }
    litryn_vector warm = {0};
    litryn_vector expected = {0};
    CHECK(facts_of(s, &warm) && facts_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    return true;
}

static bool kinds_warm_equals_cold(litryn_editor_session *s, bool within,
                                   test_allocator_state *memory)
{
    return kinds_cold_with(s, within, memory, NULL, NULL, 0);
}

/* The node index of the first graphic standing in a file: #N addresses it. */
static bool graphic_node(litryn_editor_session *s, bool own, char *out)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &v) == LITRYN_OK);
    *out = 0;
    for (size_t i = 0; i < v.node_count && !*out; ++i)
    {
        if (v.nodes[i].kind == LITRYN_PUBLISHING_NODE_GRAPHIC &&
            (v.nodes[i].whole.source_entry == 0) == own)
        {
            snprintf(out, KEY, "#%zu", i);
        }
    }
    litryn_publishing_report_destroy(&graph);
    CHECK(*out);
    return true;
}

/* The start of the first field reading a shared value in a file, as eight big-endian bytes. */
static bool binding_start(litryn_editor_session *s, bool own, unsigned char out[8])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &v) == LITRYN_OK);
    bool found = false;
    for (size_t i = 0; i < v.value_binding_count && !found; ++i)
    {
        const litryn_authored_origin o = v.value_bindings[i].origin;
        if ((o.source_entry == 0) == own && o.length)
        {
            for (size_t k = 0; k < 8; ++k)
            {
                out[k] = (unsigned char)((litryn_u64)o.start >> (56 - 8 * k));
            }
            found = true;
        }
    }
    litryn_publishing_report_destroy(&graph);
    CHECK(found);
    return true;
}

/* The graphic `#N` as the graph holds it, its x one inch further right: an update request. */
static bool current_graphic(litryn_editor_session *s, const char *id,
                            litryn_publishing_graphic *out, char page[KEY])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &v) == LITRYN_OK);
    const size_t node = (size_t)strtoul(id + 1, NULL, 10);
    bool found = false;
    for (size_t i = 0; i < v.graphic_count && !found; ++i)
    {
        if (v.graphics[i].node == node)
        {
            *out = v.graphics[i];
            found = true;
        }
    }
    CHECK(found);
    /* Its page held here, which the request outlives the graph with. */
    snprintf(page, KEY, "%s", out->page_id);
    out->page_id = page;
    litryn_publishing_report_destroy(&graph);
    out->id = id;
    out->lengths[0].absolute.numerator += out->lengths[0].absolute.denominator;
    return true;
}

/* A range over the first five characters of the story-th story with edit stops ("Cover" or "Badge"
 * in the main file's session, "Plate" or "Sigil" in the chapter's): the session's own text. */
static bool own_range(litryn_editor_session *s, size_t story, litryn_live_edit_target *out)
{
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK &&
          litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    size_t from = SIZE_MAX;
    size_t to = SIZE_MAX;
    for (size_t i = 0; i < geometry.count * 2 && to == SIZE_MAX; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) != LITRYN_OK)
        {
            continue;
        }
        if (from == SIZE_MAX && stop.logical == 0 && !stop.after && story-- == 0)
        {
            from = i;
            *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                             .generation = snap.generation,
                                             .revision = snap.revision,
                                             .attempt = snap.attempt,
                                             .publication = snap.publication,
                                             .evaluation = geometry.identity.evaluation,
                                             .resources = geometry.identity.resources,
                                             .target = stop.target,
                                             .anchor = i};
        }
        else if (from != SIZE_MAX && stop.logical == 5 && stop.after)
        {
            to = i;
        }
    }
    CHECK(from != SIZE_MAX && to != SIZE_MAX);
    out->focus = to;
    return true;
}

typedef struct
{
    litryn_editor_command_kind kind;
    /* The record's name in the main file and in the chapter; NULL for the document (the main
     * file's) or a visual target (the session's own text). */
    const char *main_target, *chapter_target;
    bool by_text;      /* The name goes in .text, else in .style. */
    const char *fresh; /* The session's own target, when it is a new name (a preset's style). */
} kind_row;

static void kind_command(const kind_row *row, bool chapter, const char *target, const char *graphic,
                         litryn_editor_command *c)
{
    const char *name =
        row->kind == LITRYN_EDITOR_GRAPHIC_PAINT || row->kind == LITRYN_EDITOR_GRAPHIC_LINE
            ? graphic
            : target;
    if (name && row->by_text)
    {
        c->text = name;
        c->length = strlen(name);
    }
    else if (name)
    {
        c->style = name;
    }
    switch (row->kind)
    {
        case LITRYN_EDITOR_STYLE_PARAGRAPH:
            c->paragraph_field = LITRYN_PUBLISHING_LEADING;
            c->paragraph_length =
                (litryn_quantity_length){.absolute = {1, 4, false}, .em = {0, 1, false}};
            break;
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_PARAGRAPH_COMPOSITION:
            c->composition_field = LITRYN_COMPOSITION_HYPHENATION;
            c->composition_amount = 0;
            break;
        case LITRYN_EDITOR_SET_COMPOSITION:
            c->composition_field = LITRYN_COMPOSITION_AUTOMATIC_PENALTY;
            c->composition_amount = 500;
            break;
        case LITRYN_EDITOR_COMPOSITION_RECORD:
        {
            static const litryn_composition_field fields[] = {LITRYN_COMPOSITION_ALIGNMENT,
                                                              LITRYN_COMPOSITION_PROTRUSION};
            static const long values[] = {1, 1};
            c->composition_fields = fields;
            c->composition_values = values;
            c->composition_count = 2;
            break;
        }
        case LITRYN_EDITOR_SET_LANGUAGE:
            c->text = "da";
            c->length = 2;
            break;
        case LITRYN_EDITOR_NON_PRINTING:
        {
            static const size_t notes[] = {1};
            c->layers = notes;
            c->layer_count = 1;
            break;
        }
        case LITRYN_EDITOR_STORY_STYLE:
            c->style = "lead";
            break;
        case LITRYN_EDITOR_PAGE_NUMBERING:
            c->furniture_field = 0;
            c->text = "roman";
            c->length = 5;
            break;
        case LITRYN_EDITOR_COUNTER_STYLE:
            /* The main file's heading counter is level 1's, the chapter's level 2's. */
            c->furniture_field = 1;
            c->frame_columns = chapter ? 2 : 1;
            c->text = "{n:A}";
            c->length = 5;
            break;
        case LITRYN_EDITOR_FRAME_PROPERTIES:
            c->frame_columns = 3;
            break;
        case LITRYN_EDITOR_GRAPHIC_PAINT:
            c->text = "rust";
            c->length = 4;
            break;
        case LITRYN_EDITOR_GRAPHIC_LINE:
            c->furniture_field = 8;
            c->text = "fill";
            c->length = 4;
            break;
        case LITRYN_EDITOR_STYLE_CREATE:
        {
            static const litryn_publishing_style_values values = {
                .written = 1u << LITRYN_PUBLISHING_STYLE_SIZE,
                .size = {.absolute = {11, 72, false}, .em = {0, 1, false}}};
            c->style_values = &values;
            break;
        }
        case LITRYN_EDITOR_BOX_EDIT:
            c->furniture_field = 12;
            c->text = "ellipse";
            c->length = 7;
            break;
        case LITRYN_EDITOR_DECORATION_FIELD:
            c->furniture_field = 0;
            c->frame_columns = 1;
            c->composition_value = 0;
            c->paragraph_choice = 2;
            c->text = chapter ? "sd" : "hd";
            c->length = 2;
            break;
        case LITRYN_EDITOR_FRAME_THREAD:
        {
            /* Its frames in the other order. */
            static const char *const main_order[] = {"t2", "t1"};
            static const char *const chapter_order[] = {"c2", "c1"};
            c->frame_order = chapter ? chapter_order : main_order;
            c->frame_count = 2;
            break;
        }
        case LITRYN_EDITOR_VALUE_SET:
            c->text = chapter ? "3mm" : "5mm";
            c->length = strlen(c->text);
            break;
        case LITRYN_EDITOR_FIGURE_SET:
            /* Figures by ordinal in the book's reading order: the main file's first. */
            c->frame_columns = chapter ? 1 : 0;
            c->furniture_field = LITRYN_EDITOR_FIGURE_ANCHOR;
            c->text = "top";
            c->length = 3;
            break;
        case LITRYN_EDITOR_FLOW_SET:
            c->furniture_field = LITRYN_PUBLISHING_SEQUENCE_LENGTHS; /* Columns. */
            c->frame_columns = 2;
            break;
        case LITRYN_EDITOR_OWNER_DECORATIONS:
        {
            /* An artwork of either file: artworks are named across the book. */
            static const char *const both[] = {"head", "side"};
            c->decorations = both;
            c->decoration_count = 2;
            break;
        }
        case LITRYN_EDITOR_GRAPHIC:
            /* The graphic as it stands, moved (current_graphic). */
            c->graphic_operation = LITRYN_PUBLISHING_GRAPHIC_UPDATE;
            c->text = NULL;
            c->length = 0;
            break;
        case LITRYN_EDITOR_FRAME_CREATE:
        {
            /* A frame on the file's page: threaded after its story's last frame, or (automatic)
             * with a story of its own. */
            static litryn_publishing_frame_create f;
            c->style = NULL;
            f = (litryn_publishing_frame_create){.columns = 1};
            f.page = chapter ? "plate" : "cover";
            if (target[0])
            {
                f.id = target;
                f.story = chapter ? "saga" : "tale";
                f.after = chapter ? "c1" : "t1";
            }
            const litryn_u64 at[LITRYN_PUBLISHING_FRAME_LENGTHS] = {10, 130, 30, 8,
                                                                    [LITRYN_PUBLISHING_GUTTER] = 4};
            for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
            {
                /* Millimetres, exact and reduced: n mm is 5n/127 in. */
                f.lengths[i] = (litryn_quantity_length){
                    .absolute = {at[i] * 5, at[i] ? 127 : 1, false}, .em = {0, 1, false}};
            }
            c->frame_create = &f;
            break;
        }
        case LITRYN_EDITOR_SET_FORMAT:
            c->wrapper = LITRYN_AUTHORED_WRAPPER_STRONG;
            c->wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
            break;
        case LITRYN_EDITOR_TEXT_STYLE:
        case LITRYN_EDITOR_PARAGRAPH_STYLE:
            c->style = row->main_target ? row->main_target : "lead";
            break;
        case LITRYN_EDITOR_PARAGRAPH_KIND:
            c->paragraph_kind = LITRYN_LIVE_KIND_HEADING;
            c->level = 2;
            break;
        default:
            break;
    }
}

static bool kinds_both_ways(bool within)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(kinds_session(within, &memory, &s) == LITRYN_OK);
    {
        litryn_vector first = {0}; /* Grants trust, as facts_of does. */
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
    }
    static const kind_row rows[] = {
        {LITRYN_EDITOR_PARAGRAPH_STYLE, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_PARAGRAPH_KIND, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_PARAGRAPH_COMPOSITION, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_SET_FORMAT, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_TEXT_STYLE, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_COMPOSITION_RECORD, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_SET_COMPOSITION, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_SET_LANGUAGE, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_STYLE_PARAGRAPH, "lead", "aside", true, NULL},
        {LITRYN_EDITOR_STYLE_COMPOSITION, "lead", "aside", false, NULL},
        {LITRYN_EDITOR_STYLE_DUPLICATE, "lead", "aside", false, NULL},
        {LITRYN_EDITOR_STYLE_CREATE, "lead", "aside", false, "made"},
        {LITRYN_EDITOR_STORY_STYLE, "opening", "river", true, NULL},
        {LITRYN_EDITOR_PAGE_NUMBERING, "opening", "river", false, NULL},
        {LITRYN_EDITOR_COUNTER_STYLE, "", "", false, NULL},
        {LITRYN_EDITOR_FRAME_PROPERTIES, "box", "plate-box", true, NULL},
        {LITRYN_EDITOR_GRAPHIC_PAINT, "", "", false, NULL},
        {LITRYN_EDITOR_GRAPHIC_LINE, "", "", false, NULL},
        {LITRYN_EDITOR_BOX_EDIT, "badge", "seal", false, NULL},
        {LITRYN_EDITOR_DECORATION_FIELD, "head", "side", false, NULL},
        {LITRYN_EDITOR_VALUE_SET, "gutter", "gap", false, NULL},
        {LITRYN_EDITOR_FRAME_THREAD, "tale", "saga", true, NULL},
        {LITRYN_EDITOR_FLOW_SET, "opening", "river", true, NULL},
        {LITRYN_EDITOR_OWNER_DECORATIONS, "opening", "river", true, NULL},
        {LITRYN_EDITOR_FIGURE_SET, "", "", false, NULL},
        {LITRYN_EDITOR_GRAPHIC, "", "", false, NULL},
        {LITRYN_EDITOR_FRAME_CREATE, "t3", "c3", false, NULL},
        {LITRYN_EDITOR_FRAME_CREATE, "", "", false, NULL},
        {LITRYN_EDITOR_VALUE_FIX, "", "", false, NULL},
    };
    litryn_u64 sequence = 100;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        const kind_row *row = rows + i;
        const bool visual = row->kind == LITRYN_EDITOR_SET_FORMAT ||
                            row->kind == LITRYN_EDITOR_TEXT_STYLE ||
                            row->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
                            row->kind == LITRYN_EDITOR_PARAGRAPH_KIND ||
                            row->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
        const bool document = !visual && !row->main_target;
        /* The other file's record first (refused, nothing changed), then the session's own. */
        for (int other = 1; other >= 0; --other)
        {
            /* The document is the main file's: the other file's in the chapter's session. */
            if (document && other != within)
            {
                continue;
            }
            /* The other file's text has no target in a book: nothing to refuse (story_starts). */
            if (visual && other)
            {
                continue;
            }
            const bool chapter = other != within;
            const char *target = chapter ? row->chapter_target : row->main_target;
            target = !other && row->fresh ? row->fresh : target;
            char graphic[KEY];
            CHECK(graphic_node(s, !other, graphic));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = row->kind};
            kind_command(row, chapter, target, graphic, &c);
            litryn_publishing_graphic moved;
            char moved_page[KEY];
            if (row->kind == LITRYN_EDITOR_GRAPHIC)
            {
                CHECK(current_graphic(s, graphic, &moved, moved_page));
                c.graphic = &moved;
            }
            unsigned char start[8];
            if (row->kind == LITRYN_EDITOR_VALUE_FIX)
            {
                CHECK(binding_start(s, !other, start));
                c.text = start;
                c.length = sizeof(start);
            }
            litryn_live_edit_target range;
            if (visual)
            {
                /* A paragraph's style and composition on the first story, formats on the
                 * second. */
                CHECK(own_range(s,
                                row->kind == LITRYN_EDITOR_SET_FORMAT ||
                                    row->kind == LITRYN_EDITOR_TEXT_STYLE,
                                &range));
                c.target = range;
                c.format_visual = true;
                c.revision = litryn_editor_session_state(s).revision;
            }
            char own[8192];
            char held[8192];
            CHECK(both_files(s, within, own, held, sizeof(own)));
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            if (other)
            {
                if (receipt.status == LITRYN_OK ||
                    receipt.tree_refusal != LITRYN_PUBLISHING_TREE_INCLUDED)
                {
                    fprintf(
                        stderr, "within %d row %zu (kind %d): other file's status %d refusal %d\n",
                        within, i, (int)row->kind, (int)receipt.status, (int)receipt.tree_refusal);
                }
                char own_after[8192];
                char held_after[8192];
                CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
                if (receipt.status == LITRYN_OK)
                {
                    fprintf(stderr, "committed %d:\n%s\n", (int)receipt.update.committed,
                            own_after);
                }
                CHECK(receipt.status != LITRYN_OK &&
                      receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                      !receipt.update.committed && !strcmp(own, own_after) &&
                      !strcmp(held, held_after));
            }
            else
            {
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                {
                    fprintf(stderr, "within %d row %zu (kind %d): own status %d refusal %d\n",
                            within, i, (int)row->kind, (int)receipt.status,
                            (int)receipt.tree_refusal);
                }
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
                char own_after[8192];
                char held_after[8192];
                CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
                /* Only the session's own file changed. */
                CHECK(strcmp(own, own_after) && !strcmp(held, held_after));
                CHECK(kinds_warm_equals_cold(s, within, &memory));
            }
        }
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Non-printing layers: the main file's \\document commits; from a chapter's session within its book
 * it is another file's and refuses `included`, both files unchanged. */
static bool non_printing_both_ways(void)
{
    static const char layered[] = "\\document(layers: [art, notes], default-layer: art)\n"
                                  "\\paginate(opening){Opening.}\n"
                                  "\\include(\"ch/one.litryn\")\n";
    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        if (within)
        {
            CHECK(open_within(layered, chapter_one, &memory, &s) == LITRYN_OK);
        }
        else
        {
            CHECK(open_book(layered, chapter_one, NULL, &memory, &s) == LITRYN_OK);
        }
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        char own[4096];
        char held[4096];
        CHECK(both_files(s, within, own, held, sizeof(own)));
        litryn_editor_command c = {.sequence = 100,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_NON_PRINTING,
                                   .layers = (const size_t[]){1},
                                   .layer_count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        char own_after[4096];
        char held_after[4096];
        CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
        if (within)
        {
            CHECK(receipt.status != LITRYN_OK &&
                  receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                  !strcmp(own, own_after) && !strcmp(held, held_after));
        }
        else
        {
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                  strstr(own_after, "non-printing") && !strcmp(held, held_after));
            CHECK(warm_equals_cold(s, chapter_one, &memory));
        }
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* The page's caret at `at` in the session's own file, as the command's selection. */
static bool caret_on_page(litryn_editor_session *s, size_t at, litryn_editor_command *c)
{
    const litryn_editor_command source = {.revision = c->revision, .from = at, .to = at};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_reveal(s, &source, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    c->format_visual = true;
    c->target = receipt.reveal;
    return true;
}

/* A setting on an empty paragraph of the session's own file, and what the caret leaving takes back
 * of it (EDITING "Settings before any text"), gone to the page's other text or to none: the other
 * file unchanged, the own one as before it. */
static bool empty_paragraph_both_ways(void)
{
    static const char opening[] = "\\paginate(opening){\nOpening.\n\n\\blankline\n}\n"
                                  "\\include(\"ch/one.litryn\")\n";
    static const char river[] = "\\paginate(river){\nRiver.\n\n\\blankline\n}\n";
    test_allocator_state memory = {0};
    for (int row = 0; row < 4; ++row)
    {
        const bool within = row % 2;
        litryn_editor_session *s = NULL;
        CHECK(two_files(within, opening, river, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        char own[256], held[256], own_after[256], held_after[256];
        CHECK(both_files(s, within, own, held, sizeof(own)));
        const char *const text = within ? river : opening;
        litryn_editor_command c = {.sequence = 100,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_PARAGRAPH_KIND,
                                   .paragraph_kind = LITRYN_LIVE_KIND_HEADING,
                                   .level = 2};
        CHECK(caret_on_page(s, (size_t)(strstr(text, "\\blankline") - text), &c));
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(both_files(s, within, own_after, held_after, sizeof(own)) &&
              strstr(own_after, "\\heading") && !strcmp(held, held_after));
        CHECK(kinds_warm_equals_cold(s, within, &memory) &&
              litryn_editor_session_history(s).provisional);
        c = (litryn_editor_command){.sequence = 101,
                                    .revision = litryn_editor_session_state(s).revision,
                                    .kind = LITRYN_EDITOR_PARAGRAPH_LEAVE,
                                    .from = SIZE_MAX,
                                    .to = SIZE_MAX};
        if (row / 2)
        {
            CHECK(caret_on_page(s, (size_t)(strchr(text, '\n') - text) + 1, &c));
        }
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(both_files(s, within, own_after, held_after, sizeof(own)) &&
              !strcmp(own, own_after) && !strcmp(held, held_after));
        CHECK(!litryn_editor_session_history(s).steps);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A paragraph's own fields in a book, from each file's session: one is written on its scope, a box
 * shown, both moved into a new style of the session's own file, more moved into that style, a field
 * and the style taken away; a numbered element's own option and its kind's. A style the other file
 * declares, a paragraph's or a kind's, is refused `included`, every file unchanged. */
static bool paragraph_fields_both_ways(void)
{
    /* Each file declares a style, `tone` and `cone`, and one level's numbering. */
    static const char main[] =
        "\\style(tone, font-size: 11pt)\n\\style(for: \\heading(level: 1), numbering: \"{n}\")\n"
        "\\paginate(opening){\n\\heading(level: 1){Own}\n\n\\heading(level: 2){Other}\n\nAlpha.\n\n"
        "\\block(cone, space-before: 3pt){Under.}\n}\n\\include(\"ch/one.litryn\")\n";
    static const char chapter[] =
        "\\style(cone, font-size: 9pt)\n\\style(for: \\heading(level: 2), numbering: \"{n}\")\n"
        "\\paginate(river){\n\\heading(level: 2){Own}\n\n\\heading(level: 1){Other}\n\nAlpha.\n\n"
        "\\block(tone, space-before: 3pt){Under.}\n}\n";
    static const litryn_quantity_length six = {.absolute = {1, 12, false}, .em = {0, 1, false}};

    static const struct
    {
        const char *text; /* The paragraph the caret stands in. */
        litryn_editor_command c;
        const char *holds; /* What the session's own file then holds; NULL: refused. */
    } rows[] = {
        {"Alpha.",
         {.frame_fields = 2, .paragraph_field = LITRYN_PUBLISHING_SPACE_BEFORE},
         "\\block(space-before: 6pt){Alpha.}"},
        {"Alpha.", {.furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_ON}, "stroke: black){Alpha.}"},
        {"Alpha.",
         {.furniture_field = LITRYN_LIVE_PARAGRAPH_NEW_STYLE, .style = "noted"},
         "\\style(noted, space-before: 6pt, stroke: black)"},
        {"Alpha.",
         {.frame_fields = 2, .paragraph_field = LITRYN_PUBLISHING_SPACE_AFTER},
         "\\block(noted, space-after: 6pt){Alpha.}"},
        {"Alpha.",
         {.furniture_field = LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE},
         "\\style(noted, space-before: 6pt, stroke: black, space-after: 6pt)"},
        {"Alpha.",
         {.frame_fields = 2, .paragraph_field = LITRYN_PUBLISHING_SPACE_AFTER},
         "\\block(noted, space-after: 6pt){Alpha.}"},
        {"Alpha.", {.furniture_field = LITRYN_LIVE_PARAGRAPH_CLEAR}, "\\block(noted){Alpha.}"},
        {"Alpha.", {.furniture_field = LITRYN_LIVE_PARAGRAPH_NO_STYLE}, "\n\nAlpha."},
        {"Own", {.frame_fields = 5, .frame_columns = 1, .text = "3", .length = 1}, ", start: 3)"},
        {"Own",
         {.frame_fields = 6, .frame_columns = 0, .text = "{n:A}", .length = 5},
         "numbering: \"{n:A}\""},
        {"Other", {.frame_fields = 6, .frame_columns = 0, .text = "{n:A}", .length = 5}, NULL},
        {"Under.", {.furniture_field = LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE}, NULL},
        {"Under.",
         {.furniture_field = LITRYN_LIVE_PARAGRAPH_NEW_STYLE, .style = "based"},
         "\\style(based, base: "},
    };

    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK(two_files(within, main, chapter, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
        {
            char own[1024], held[1024], own_after[1024], held_after[1024];
            CHECK(both_files(s, within, own, held, sizeof(own)));
            litryn_editor_command c = rows[i].c;
            c.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS;
            c.sequence = litryn_editor_session_sequence(s) + 1;
            c.revision = litryn_editor_session_state(s).revision;
            c.paragraph_length = six;
            CHECK(caret_on_page(s, (size_t)(strstr(own, rows[i].text) - own), &c));
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            CHECK(both_files(s, within, own_after, held_after, sizeof(own)));
            const bool right = rows[i].holds
                                   ? receipt.status == LITRYN_OK && receipt.update.committed &&
                                         strstr(own_after, rows[i].holds)
                                   : receipt.status != LITRYN_OK && !receipt.update.committed &&
                                         receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                                         !strcmp(own, own_after);
            if (!right)
            {
                fprintf(stderr, "paragraph fields within %d row %zu: status %d refusal %d\n%s\n",
                        within, i, (int)receipt.status, (int)receipt.tree_refusal, own_after);
            }
            CHECK(right && !strcmp(held, held_after));
            CHECK(!rows[i].holds || kinds_warm_equals_cold(s, within, &memory));
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A file of the book whose table ends in `cell`, a `^` the caret there: where it stands. */
static size_t table_file(const char *head, const char *cell, const char *tail, char out[256])
{
    const size_t caret = strcspn(cell, "^");
    const int length = snprintf(out, 256, "%s\\table{\\row{Aa | %.*s%s}}\n}\n%s", head, (int)caret,
                                cell, cell + caret + 1, tail);
    CHECK(cell[caret] && length > 0 && length < 256);
    return strlen(head) + strlen("\\table{\\row{Aa | ") + caret;
}

/* Text commands on the page and in Source change the session's own file.
 * The copy of the same table in the other file keeps its bytes. */
static bool text_commands_both_ways(void)
{
    static const struct
    {
        litryn_editor_command_kind kind;
        const char *text, *cell, *after; /* The table's last cell. */
    } commands[] = {{LITRYN_EDITOR_TABLE_EDIT, NULL, "^Bb", "\\cell{^} | Bb"},
                    {LITRYN_EDITOR_PARAGRAPH_LEVEL, NULL, "\\cell{\\heading{^Bb}}",
                     "\\cell{\\heading(level: 2){^Bb}}"},
                    {LITRYN_EDITOR_ELEMENT_STYLE, "quiet", "\\cell{\\heading{^Bb}}",
                     "\\cell{\\heading(style: quiet){^Bb}}"},
                    {LITRYN_EDITOR_LINK_EDIT, "https://a.example", "^Bb",
                     "\\link(\"https://a.example\"){https://a.example}^Bb"},
                    {LITRYN_EDITOR_INSERT, "\\tab", "^Bb", "\\tab()^Bb"},
                    {LITRYN_EDITOR_REFERENCE, "river", "See^.", "See\\ref(river, show: page)^."},
                    {LITRYN_EDITOR_REFERENCE, "later", "\\cell{\\heading{Later}\n\nSee^.}",
                     "\\cell{\\heading(later){Later}\n\nSee\\ref(later, show: page)^.}"}};

    static const char *const heads[] = {"\\style(quiet, color: gray)\n\\paginate(opening){\n",
                                        "\\paginate(river){\n"};
    static const char *const tails[] = {"\\include(\"ch/one.litryn\")\n", ""};
    test_allocator_state memory = {0};
    for (size_t row = 0; row < 4 * sizeof(commands) / sizeof(*commands); ++row)
    {
        const bool within = row % 2;
        const char *const text = commands[row / 4].text;
        char files[2][256], own[256], held[256], own_after[256], held_after[256], wanted[256];
        size_t at = 0;
        for (size_t i = 0; i < 2; ++i)
        {
            const size_t caret = table_file(heads[i], commands[row / 4].cell, tails[i], files[i]);
            at = i == within ? caret : at;
        }
        const size_t left =
            table_file(heads[within], commands[row / 4].after, tails[within], wanted);
        litryn_editor_session *s = NULL;
        CHECK(two_files(within, files[0], files[1], &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        CHECK(both_files(s, within, own, held, sizeof(own)));
        litryn_editor_command c = {.sequence = 100,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = commands[row / 4].kind,
                                   .from = at,
                                   .to = at,
                                   .table_operation = LITRYN_TABLE_COLUMN_BEFORE,
                                   .deeper = true,
                                   .insert_place = LITRYN_LIVE_INSERT_LINE,
                                   .text = text,
                                   .length = text ? strlen(text) : 0};
        if (c.kind == LITRYN_EDITOR_REFERENCE)
        {
            c.reference.show = LITRYN_LIVE_REFERENCE_PAGE;
            const char *const call = strstr(own, "\\heading{Later}");
            if (call)
            {
                c.reference.from = (size_t)(call - own);
                c.reference.to = c.reference.from + strlen("\\heading{Later}");
            }
        }
        CHECK(row % 4 < 2 || caret_on_page(s, at, &c));
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed && receipt.has_selection &&
              receipt.selection_from == left);
        CHECK(both_files(s, within, own_after, held_after, sizeof(own)) &&
              !strcmp(own_after, wanted) && !strcmp(held, held_after));
        CHECK(kinds_warm_equals_cold(s, within, &memory));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* Fonts added from either session are declared in that session's own file, the other unchanged:
 * Tinos's four faces, each one Undo step, so that the book's text has every face it needs. */
static bool font_added_in_own_file(void)
{
    static const char *const faces[] = {"Regular", "Bold", "Italic", "BoldItalic"};
    static unsigned char bytes[4][1 << 20];
    const unsigned char *fonts[4];
    size_t lengths[4];
    for (size_t i = 0; i < 4; ++i)
    {
        char where[1024];
        CHECK(snprintf(where, sizeof(where), "%s/dependencies/fonts/tinos/Tinos-%s.ttf",
                       LITRYN_TEST_ROOT, faces[i]) < (int)sizeof(where));
        FILE *f = fopen(where, "rb");
        CHECK(f != NULL);
        lengths[i] = fread(bytes[i], 1, sizeof(bytes[i]), f);
        fclose(f);
        CHECK(lengths[i] > 0 && lengths[i] < sizeof(bytes[i]));
        fonts[i] = bytes[i];
    }
    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK(kinds_session(within, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        char own[8192];
        char held[8192];
        CHECK(both_files(s, within, own, held, sizeof(own)));
        /* Each file supplied, then all four declared as their files describe themselves, in one
         * edit. */
        char paths[128];
        size_t length = 0;
        for (unsigned face = 0; face < 4; ++face)
        {
            char *path = paths + length;
            length +=
                (size_t)snprintf(path, sizeof(paths) - length, "fonts/tinos-%u.ttf", face) + 1;
            CHECK(litryn_editor_session_library_supply(s, path, fonts[face], lengths[face]) ==
                  LITRYN_OK);
        }
        litryn_editor_command c = {.sequence = 100,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_FONT_ADD,
                                   .text = paths,
                                   .length = length};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        char own_after[8192];
        char held_after[8192];
        CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
        CHECK(strstr(own_after, "\\font(\"Tinos\", file: \"fonts/tinos-0.ttf\")\n"
                                "\\font(\"Tinos\", file: \"fonts/tinos-1.ttf\", font-weight: 700)\n"
                                "\\font(\"Tinos\", file: \"fonts/tinos-2.ttf\", italic: true)\n"
                                "\\font(\"Tinos\", file: \"fonts/tinos-3.ttf\", font-weight: 700, "
                                "italic: true)") &&
              !strcmp(held, held_after));
        CHECK(kinds_cold_with(s, within, &memory, fonts, lengths, 4));
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* The id of the first page a file's paginate generates. */
static bool generated_page(litryn_editor_session *s, bool own, char *out)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &v) == LITRYN_OK);
    *out = 0;
    for (size_t i = 0; i < v.page_count && !*out; ++i)
    {
        const size_t flow = litryn_publishing_page_definition_at(v.order, i)->sequence;
        if (flow < v.sequence_count && (v.sequences[flow].whole.source_entry == 0) == own)
        {
            snprintf(out, KEY, "%s", litryn_publishing_page_at(v.order, i).id);
        }
    }
    litryn_publishing_report_destroy(&graph);
    CHECK(*out);
    return true;
}

/* A frame with its own story and a new rectangle, created on each file's declared page and on a
 * page its paginate generates. Another file's page refuses `included` with both files unchanged;
 * a generated page holds no frame of its own (LANGUAGE §4), so the session's own refuses one as
 * in one file, unchanged and not as included, and takes the rectangle into its paginate's text,
 * free (EDITOR_APP "Drawing on a paginate's page"); the session's own declared page commits warm
 * equal to cold. */
static bool new_objects_both_ways(void)
{
    test_allocator_state memory = {0};
    const litryn_quantity_length inch = {.absolute = {1, 1, false}, .em = {0, 1, false}};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK(kinds_session(within, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        litryn_u64 sequence = 100;
        for (int automatic = 1; automatic >= 0; --automatic)
        {
            /* Other generated, other declared, own generated, own declared. */
            for (int target = 0; target < 4; ++target)
            {
                const bool other = target < 2;
                const bool generated = !(target & 1);
                const bool chapter = other != within;
                char page[KEY];
                if (generated)
                {
                    CHECK(generated_page(s, !other, page));
                }
                else
                {
                    snprintf(page, sizeof(page), "%s", chapter ? "plate" : "cover");
                }
                litryn_publishing_frame_create f = {.columns = 1};
                f.page = page;
                for (size_t i = 0; i < 4; ++i)
                {
                    f.lengths[i] = inch;
                }
                for (size_t i = 4; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
                {
                    f.lengths[i] =
                        (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
                }
                f.lengths[LITRYN_PUBLISHING_GUTTER].absolute =
                    (litryn_quantity_rational){20, 127, false};
                litryn_publishing_graphic g = {.id = "",
                                               .page_id = page,
                                               .kind = LITRYN_PUBLISHING_RECTANGLE,
                                               .lengths = {inch, inch, inch, inch, inch}};
                litryn_editor_command c = {.sequence = sequence++,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = automatic ? LITRYN_EDITOR_FRAME_CREATE
                                                             : LITRYN_EDITOR_GRAPHIC,
                                           .frame_create = automatic ? &f : NULL,
                                           .graphic = automatic ? NULL : &g,
                                           .graphic_operation = LITRYN_PUBLISHING_GRAPHIC_CREATE};
                char own[8192];
                char held[8192];
                CHECK(both_files(s, within, own, held, sizeof(own)));
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
                char own_after[8192];
                char held_after[8192];
                CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
                if (other || (generated && automatic))
                {
                    CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                          (receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED) == other &&
                          !strcmp(own, own_after) && !strcmp(held, held_after));
                }
                else
                {
                    if (receipt.status != LITRYN_OK)
                    {
                        fprintf(stderr, "new object on %s within %d automatic %d: status %d\n",
                                page, within, automatic, (int)receipt.status);
                    }
                    CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                          strcmp(own, own_after) && !strcmp(held, held_after));
                    CHECK(kinds_warm_equals_cold(s, within, &memory));
                }
            }
        }
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A new page from each session follows that session's own file's last declaration, with the
 * reference page's paper whichever file holds it: only the own file changes, warm equal to cold. */
static bool new_pages_both_ways(void)
{
    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK(kinds_session(within, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        for (int reference = 0; reference < 2; ++reference)
        {
            const char *page = reference ? "plate" : "cover"; /* The chapter's, the main file's. */
            char own[8192];
            char held[8192];
            CHECK(both_files(s, within, own, held, sizeof(own)));
            litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_PAGE_CREATE,
                                       .text = page,
                                       .length = strlen(page)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            char own_after[8192];
            char held_after[8192];
            CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
            CHECK(!strcmp(held, held_after) && strlen(own_after) > strlen(own));
            /* The new \page follows the own file's last declaration. */
            CHECK(strstr(own_after, "\\page(width: ") != NULL);
            CHECK(kinds_warm_equals_cold(s, within, &memory));
        }
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A new page copies its reference page's paper, bleed and decorations as written: the session's
 * own page's are copied into its file; another file's decorations are that file's bytes, and
 * refuse `included` with every file unchanged. */
static bool new_page_copies_own_decorations(void)
{
    static const char main[] =
        "\\artwork(head){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.2in, fill: black)}\n"
        "\\page(cover, size: a6, bleed: 3mm, decorations: [head]){}\n"
        "\\paginate(opening){Text.}\n"
        "\\include(\"ch/one.litryn\")\n";
    static const char chapter[] =
        "\\artwork(side){\\rectangle(x: 0in, y: 0in, width: 0.2in, height: 1in, fill: black)}\n"
        "\\page(plate, size: a6, decorations: [side]){}\n"
        "\\paginate(river){Below.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(main, chapter, NULL, &memory, &s) == LITRYN_OK);
    litryn_vector first = {0};
    CHECK(facts_of(s, &first));
    litryn_vector_destroy(&first);
    for (int reference = 0; reference < 2; ++reference)
    {
        const char *page = reference ? "plate" : "cover";
        char own[4096];
        char held[4096];
        CHECK(both_files(s, false, own, held, sizeof(own)));
        litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_PAGE_CREATE,
                                   .text = page,
                                   .length = strlen(page)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        char own_after[4096];
        char held_after[4096];
        CHECK(both_files(s, false, own_after, held_after, sizeof(own_after)));
        CHECK(!strcmp(held, held_after));
        if (reference)
        {
            CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                  receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                  !strcmp(own, own_after));
        }
        else
        {
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(strstr(own_after, "bleed: ") && strstr(own_after, "decorations: [head])"));
        }
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Page order in a book (LANGUAGE §7): the order's units (designed pages and paginates) are
 * each file's declarations, and pages of different files interleave by \include. A permutation
 * moving only the session's own units among their own places is written in its file, around
 * another file's \include as well, warm equal to cold; one moving another file's unit refuses
 * `included`, every file unchanged. Both ways: from the main file's session and the chapter's. */
static bool page_order_both_ways(void)
{
    static const char main[] = "\\page(a, size: a6){}\n"
                               "\\include(\"ch/one.litryn\")\n"
                               "\\page(z, size: a6){}\n";
    static const char chapter[] = "\\page(c1, size: a6){}\n"
                                  "\\paginate(river){Below.}\n";
    static const char *const orders[2][2][4] = {
        /* From the main file's session: its own a and z swapped; the chapter's two swapped. */
        {{"z", "c1", "river", "a"}, {"a", "river", "c1", "z"}},
        /* From the chapter's: its own two swapped; the main file's swapped. */
        {{"a", "river", "c1", "z"}, {"z", "c1", "river", "a"}}};
    static const char *const written[2] = {
        "\\page(z, size: a6){}\n\\include(\"ch/one.litryn\")\n\\page(a, size: a6){}\n",
        "\\paginate(river){Below.}\n\\page(c1, size: a6){}\n"};
    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK((within ? open_within(main, chapter, &memory, &s)
                      : open_book(main, chapter, NULL, &memory, &s)) == LITRYN_OK);
        litryn_vector first = {0};
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        /* The other file's units first (refused, nothing changed), then the session's own. */
        for (int other = 1; other >= 0; --other)
        {
            const char *const *order = orders[within][other];
            char own[4096];
            char held[4096];
            CHECK(both_files(s, within, own, held, sizeof(own)));
            litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_PAGE_ORDER,
                                       .page_order = order,
                                       .page_count = 4};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            char own_after[4096];
            char held_after[4096];
            CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
            CHECK(!strcmp(held, held_after));
            if (other)
            {
                CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                      receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                      !strcmp(own, own_after));
            }
            else
            {
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                      !strcmp(own_after, written[within]));
                CHECK(kinds_warm_equals_cold(s, within, &memory));
            }
        }
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Fit and Extend in a book (LANGUAGE §7): each proposal is measured in the book, every other
 * file read as the session's composition reads it. A route of the session's own file fits or
 * extends in its file, warm equal to cold; another file's refuses `included`, and so does a route
 * of the session's own story ending in another file's frame, every file unchanged. Both ways. */
static bool fit_both_ways(void)
{
    static const char main[] =
        "\\page(cover, size: a6){\\frame(t1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
        "\\frame(t2, x: 10mm, y: 60mm, width: 60mm, height: 8mm)}\n"
        "\\story(tale, through: [t1]){One two three four five six seven eight nine ten eleven "
        "twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty.}\n"
        "\\story(mixed, through: [t2, c2]){Alpha beta gamma delta epsilon zeta eta theta iota "
        "kappa lambda mu nu xi omicron pi rho sigma tau upsilon phi chi psi omega.}\n"
        "\\include(\"ch/one.litryn\")\n";
    static const char chapter[] =
        "\\page(plate, size: a6){\\frame(c1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
        "\\frame(c2, x: 10mm, y: 60mm, width: 60mm, height: 8mm)}\n"
        "\\story(saga, through: [c1]){One two three four five six seven eight nine ten eleven "
        "twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty.}\n";
    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        for (unsigned action = 0; action < 2; ++action)
        {
            litryn_editor_session *s = NULL;
            CHECK((within ? open_within(main, chapter, &memory, &s)
                          : open_book(main, chapter, NULL, &memory, &s)) == LITRYN_OK);
            litryn_vector first = {0};
            CHECK(facts_of(s, &first));
            litryn_vector_destroy(&first);
            /* The other file's route, then (from the main file) its own story ending in the
             * chapter's frame, both refused; then the session's own. */
            const char *const frames[3] = {within ? "t1" : "c1", within ? NULL : "t2",
                                           within ? "c1" : "t1"};
            for (size_t k = 0; k < 3; ++k)
            {
                if (!frames[k])
                {
                    continue;
                }
                char own[4096];
                char held[4096];
                CHECK(both_files(s, within, own, held, sizeof(own)));
                litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = LITRYN_EDITOR_FRAME_FIT,
                                           .text = frames[k],
                                           .length = strlen(frames[k]),
                                           .composition_value = action};
                litryn_editor_receipt receipt;
                CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
                char own_after[4096];
                char held_after[4096];
                CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
                CHECK(!strcmp(held, held_after));
                if (k < 2)
                {
                    if (receipt.status == LITRYN_OK ||
                        receipt.tree_refusal != LITRYN_PUBLISHING_TREE_INCLUDED)
                        fprintf(stderr, "fit within %d action %u frame %s: status %d refusal %d\n",
                                within, action, frames[k], (int)receipt.status,
                                (int)receipt.tree_refusal);
                    CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                          receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                          !strcmp(own, own_after));
                    continue;
                }
                if (receipt.status != LITRYN_OK || !receipt.update.committed)
                    fprintf(stderr, "fit within %d action %u: status %d fit %d\n", within, action,
                            (int)receipt.status, (int)receipt.fit_outcome);
                CHECK(receipt.status == LITRYN_OK && receipt.update.committed &&
                      receipt.fit_outcome == LITRYN_FRAME_FIT_READY);
                /* Fit writes the frame's height and nothing else; Extend lists a new frame after
                 * it in its story and adds a page for it. */
                const char *frame = within ? "\\frame(c1, x: 10mm, y: 10mm, width: 60mm, height: "
                                           : "\\frame(t1, x: 10mm, y: 10mm, width: 60mm, height: ";
                const size_t at = strlen(own) - strlen(strstr(own, frame)) + strlen(frame);
                if (action)
                {
                    CHECK(strstr(own_after, within ? "through: [c1, " : "through: [t1, ") &&
                          strstr(strstr(own_after, "\\page(") + 1, "\\page("));
                }
                else
                {
                    const char *end = strchr(own + at, ')');
                    const char *end_after = strchr(own_after + at, ')');
                    CHECK(!strncmp(own, own_after, at) && end_after && !strcmp(end, end_after) &&
                          strncmp(own + at, own_after + at, strlen(own + at) - strlen(end)));
                }
                CHECK(kinds_warm_equals_cold(s, within, &memory));
            }
            litryn_editor_session_destroy(s);
        }
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* The page tree in a book (LANGUAGE §7). Ids are spelled with '?' for the session's own file
 * (t in the main file, c in the chapter) and '!' for the other's. */
typedef struct
{
    litryn_publishing_tree_action_kind action;
    const char *ids[2];
    const char *before;
    const char *at; /* What the session's own file holds after it commits; NULL: refused. */
} tree_row;

static void tree_spell(const char *spelled, bool within, char out[KEY])
{
    memset(out, 0, KEY);
    for (size_t i = 0; spelled && spelled[i] && i + 1 < KEY; ++i)
    {
        out[i] = spelled[i] == '?'   ? (within ? 'c' : 't')
                 : spelled[i] == '!' ? (within ? 't' : 'c')
                                     : spelled[i];
    }
}

static bool tree_in(litryn_editor_session *s, const tree_row *row, bool within,
                    litryn_editor_receipt *out)
{
    char named[2][KEY], before[KEY];
    const char *ids[2] = {named[0], named[1]};
    litryn_publishing_tree_request q = {.action = row->action, .ids = ids, .before = before};
    for (; q.count < 2 && row->ids[q.count]; ++q.count)
    {
        tree_spell(row->ids[q.count], within, named[q.count]);
    }
    tree_spell(row->before, within, before);
    if (row->action == LITRYN_PUBLISHING_TREE_RENAME)
    {
        q.name = "renamed";
    }
    q.dx = (litryn_quantity_length){.absolute = {1, 2, false}, .em = {0, 1, false}};
    q.dy = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = LITRYN_EDITOR_PAGE_TREE,
                               .tree = &q};
    CHECK(litryn_editor_session_execute(s, &c, out) == LITRYN_OK);
    return true;
}

/* Front, back, move, group, translate, delete, rename and copy on the session's own nodes commit in
 * its file, warm equal to cold, with the other file's bytes unchanged; on another file's node, or
 * with another file's node as its place, they refuse `included`. A frame listed in another file's
 * story is deleted with that file's `through:` entry, and renamed with it, in one book
 * transaction, and Undo restores both files (frame_delete_across_files covers every way). One in
 * the session's own story naming another file's frame is deleted from that list, or renamed in it
 * (with its own declaration). The session's own outline is renamed, another file's refuses. Copy is
 * tried on every `#N`. Every refusal changes no file. Both ways. The other tree actions:
 * page_tree_tools_both_ways. */
static bool page_tree_both_ways(void)
{
    static const char main[] =
        "\\page(cover, size: a6){\\frame(t1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
        "\\frame(t2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n"
        "\\frame(t3, x: 10mm, y: 50mm, width: 60mm, height: 8mm)\n"
        "\\rectangle(x: 1in, y: 3in, width: 1in, height: 1in, fill: black)}\n"
        "\\story(tale, through: [t1, t3]){Tale.}\n"
        "\\let(t9: \\path{\\move(x: 0in, y: 0in) \\to(x: 1in, y: 0in)})\n"
        "\\include(\"ch/one.litryn\")\n";
    static const char chapter[] =
        "\\page(plate, size: a6){\\frame(c1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
        "\\frame(c2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n"
        "\\frame(c3, x: 10mm, y: 50mm, width: 60mm, height: 8mm)\n"
        "\\rectangle(x: 1in, y: 3in, width: 1in, height: 1in, fill: black)}\n"
        "\\story(saga, through: [c1, c3]){Saga.}\n"
        "\\story(cross, through: [c2, t2]){Cross.}\n"
        "\\let(c9: \\path{\\move(x: 0in, y: 0in) \\to(x: 1in, y: 0in)})\n";
    /* Each committing row is undone before the next, so every row starts from the files above. */
    static const tree_row rows[] = {
        {LITRYN_PUBLISHING_TREE_FRONT, {"!1"}, NULL, NULL},
        {LITRYN_PUBLISHING_TREE_FRONT, {"?1"}, NULL, "fill: black)\\frame(?1, x: 10mm"},
        {LITRYN_PUBLISHING_TREE_BACK, {"!3"}, NULL, NULL},
        {LITRYN_PUBLISHING_TREE_BACK, {"?3"}, NULL, "a6){\\frame(?3, x: 10mm, y: 50mm"},
        {LITRYN_PUBLISHING_TREE_MOVE, {"!1"}, "!3", NULL},
        {LITRYN_PUBLISHING_TREE_MOVE, {"?1"}, "!3", NULL},
        {LITRYN_PUBLISHING_TREE_MOVE,
         {"?1"},
         "?3",
         "a6){\n\\frame(?2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n"
         "\\frame(?1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n\\frame(?3, "},
        {LITRYN_PUBLISHING_TREE_GROUP, {"!1", "!2"}, NULL, NULL},
        {LITRYN_PUBLISHING_TREE_GROUP, {"?1", "?2"}, NULL, "a6){\\group{\\frame(?1, "},
        {LITRYN_PUBLISHING_TREE_TRANSLATE, {"!1"}, NULL, NULL},
        {LITRYN_PUBLISHING_TREE_TRANSLATE,
         {"?1"},
         NULL,
         "\\frame(?1, x: 22.7mm, y: 10mm, width: 60mm"},
        {LITRYN_PUBLISHING_TREE_DELETE, {"!3"}, NULL, NULL},
        {LITRYN_PUBLISHING_TREE_DELETE, {"?3"}, NULL, "through: ?1)"},
        {LITRYN_PUBLISHING_TREE_RENAME, {"!1"}, NULL, NULL},
        {LITRYN_PUBLISHING_TREE_RENAME, {"?1"}, NULL, "\\frame(renamed, x: 10mm"},
        {LITRYN_PUBLISHING_TREE_RENAME, {"?1"}, NULL, "through: [renamed, ?3]"},
        /* An outline renamed: the session's own (its uses in any file follow it). */
        {LITRYN_PUBLISHING_TREE_RENAME, {"?9"}, NULL, "\\let(renamed: \\path{"},
        {LITRYN_PUBLISHING_TREE_RENAME, {"!9"}, NULL, NULL},
    };
    test_allocator_state memory = {0};
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK((within ? open_within(main, chapter, &memory, &s)
                      : open_book(main, chapter, NULL, &memory, &s)) == LITRYN_OK);
        char own[4096];
        char held[4096];
        CHECK(both_files(s, within, own, held, sizeof(own)));
        CHECK(!strcmp(within ? chapter : main, own) && !strcmp(within ? main : chapter, held));
        /* t2 is listed by the chapter's story: deleted from the main file's session with the
         * chapter's entry, and renamed there with it, each one book transaction; c2's deletion
         * from the chapter's session leaves that list naming t2 alone, and its renaming renames
         * it there. */
        static const tree_row cross[2][2] = {
            {{LITRYN_PUBLISHING_TREE_DELETE, {"?2"}, NULL, "height: 8mm)\n\\frame(t3, x: 10mm"},
             {LITRYN_PUBLISHING_TREE_RENAME, {"?2"}, NULL, "\\frame(renamed, x: 10mm, y: 30mm"}},
            {{LITRYN_PUBLISHING_TREE_DELETE, {"?2"}, NULL, "\\story(cross, through: t2)"},
             {LITRYN_PUBLISHING_TREE_RENAME,
              {"?2"},
              NULL,
              "\\story(cross, through: [renamed, t2])"}},
        };
        /* What the other file holds after a row commits; NULL: unchanged. */
        static const char *const cross_held[2][2] = {
            {"\\story(cross, through: c2)", "\\story(cross, through: [c2, renamed])"},
            {NULL, NULL}};
        const size_t count = sizeof(rows) / sizeof(rows[0]);
        for (size_t i = 0; i < count + 2; ++i)
        {
            const tree_row *row = i < count ? rows + i : &cross[within][i - count];
            const char *held_at = i < count ? NULL : cross_held[within][i - count];
            litryn_editor_receipt receipt;
            CHECK(tree_in(s, row, within, &receipt));
            char own_after[4096];
            char held_after[4096];
            CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
            char at[256] = {0};
            for (size_t k = 0; row->at && row->at[k] && k + 1 < sizeof(at); ++k)
            {
                at[k] = row->at[k] == '?' ? (within ? 'c' : 't') : row->at[k];
            }
            if ((row->at != NULL) != (receipt.status == LITRYN_OK) ||
                (row->at && !strstr(own_after, at)) ||
                (!row->at && receipt.tree_refusal != LITRYN_PUBLISHING_TREE_INCLUDED))
            {
                fprintf(stderr, "tree within %d row %zu: status %d refusal %d\n%s\n", within, i,
                        (int)receipt.status, (int)receipt.tree_refusal, own_after);
            }
            CHECK(held_at ? strstr(held_after, held_at) && strcmp(held, held_after)
                          : !strcmp(held, held_after));
            if (!row->at)
            {
                CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                      receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                      !strcmp(own, own_after));
                continue;
            }
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed && strstr(own_after, at));
            CHECK(kinds_warm_equals_cold(s, within, &memory));
            const litryn_editor_command undo = {.sequence = litryn_editor_session_sequence(s) + 1,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
            CHECK(!strcmp(own, own_after) && !strcmp(held, held_after));
        }
        /* Copy, by every node's `#N` (the book's nodes in order, its files' as included): the
         * session's own rectangle, its only shape, is copied after itself in its file, moved
         * half an inch; each of the other file's four nodes, its rectangle among them, refuses
         * `included`; the session's three frames are no shape, and past the nodes none is
         * known. */
        size_t copied = 0;
        size_t included = 0;
        size_t frames = 0;
        size_t unknown = 0;
        for (size_t n = 0; n < 24; ++n)
        {
            tree_row row = {LITRYN_PUBLISHING_TREE_COPY, {NULL}, NULL, NULL};
            char spelled[16];
            snprintf(spelled, sizeof(spelled), "#%zu", n);
            row.ids[0] = spelled;
            litryn_editor_receipt receipt;
            CHECK(tree_in(s, &row, within, &receipt));
            char own_after[4096];
            char held_after[4096];
            CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
            CHECK(!strcmp(held, held_after));
            if (receipt.status != LITRYN_OK)
            {
                CHECK(!receipt.update.committed && !strcmp(own, own_after));
                included += receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED;
                frames += receipt.tree_refusal == LITRYN_PUBLISHING_TREE_NOT_SHARED;
                unknown += receipt.tree_refusal == LITRYN_PUBLISHING_TREE_UNKNOWN;
                continue;
            }
            ++copied;
            CHECK(receipt.update.committed &&
                  strstr(own_after, "fill: black)\n\\rectangle(x: 1.5in, y: 3in, width: 1in, "
                                    "height: 1in, fill: black)}"));
            CHECK(kinds_warm_equals_cold(s, within, &memory));
            const litryn_editor_command undo = {.sequence = litryn_editor_session_sequence(s) + 1,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
            CHECK(!strcmp(own, own_after) && !strcmp(held, held_after));
        }
        CHECK(copied == 1 && included == 4 && frames == 3 && unknown == 24 - 8);
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* The other tree actions in a book, and image edits (LANGUAGE §7). Each file holds the same
 * records, '?' spelling the session's own file's names and '!' the other's: an artwork used and
 * masked from the other file, one a figure there pictures, an outline the other file clips with,
 * a page with a group, an image and a use of the other's artwork, and a page decorated with its
 * own artwork. */
static const char tools_text[] =
    "\\artwork(?mark){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: black)}\n"
    "\\artwork(?fig){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: black)}\n"
    "\\let(?clip: \\union{\\rectangle(width: 1in, height: 1in) \\ellipse(width: 1in, height: "
    "2in)})\n"
    "\\page(?page, size: a6){\\group(x: 1in, y: 1in){\\rectangle(x: 0in, y: 0in, width: 1in, "
    "height: 1in, fill: black)}\n"
    "\\group(clip: !clip){\\rectangle(x: 1in, y: 3in, width: 1in, height: 1in, fill: black)}\n"
    "\\group(mask: !mark){\\rectangle(x: 2in, y: 3in, width: 1in, height: 1in, fill: black)}\n"
    "\\image(\"images/p.png\", x: 1in, y: 4in, width: 1in)\n"
    "\\!mark(x: 1in, y: 2in)}\n"
    "\\page(?blank, size: a6, decorations: [?mark]){}\n"
    "\\paginate(?open){\\figure(?f){\\group(width: 1in, height: 0.5in, alt: \"F\"){\\!fig}"
    "\\caption{F.}}}\n";

static void tools_spell(const char *spelled, bool within, char *out, size_t size)
{
    size_t i = 0;
    for (; spelled[i] && i + 1 < size; ++i)
    {
        out[i] = spelled[i] == '?'   ? (within ? 'c' : 't')
                 : spelled[i] == '!' ? (within ? 't' : 'c')
                                     : spelled[i];
    }
    out[i] = 0;
}

/* The book's two files (the main file `t`, the chapter `c`) and its image. */
static bool tools_files(char *main, char *chapter, size_t size)
{
    /* The main file's document decorations stand on the chapter's pages too. */
    static const char document[] = "\\document(decorations: [tmark])\n";
    memcpy(main, document, sizeof(document));
    tools_spell(tools_text, false, main + strlen(document), size - strlen(document));
    tools_spell(tools_text, true, chapter, size);
    CHECK(strlen(main) + 32 < size);
    strcat(main, "\\include(\"ch/one.litryn\")\n");
    return true;
}

static bool tools_session(bool within, test_allocator_state *memory, litryn_editor_session **out)
{
    char main[4096];
    char chapter[4096];
    CHECK(tools_files(main, chapter, sizeof(main)));
    litryn_live_policy policy = session_policy();
    const char *own = within ? chapter : main;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), within ? 44 : 42,
                                                  &policy, own, strlen(own), NULL, 0, NULL,
                                                  out) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(*out, within ? "book.litryn" : "ch/one.litryn",
                                               within ? main : chapter,
                                               strlen(within ? main : chapter)) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(*out, "images/p.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    if (within)
    {
        CHECK(litryn_editor_session_book_context(*out, "book.litryn", "ch/one.litryn") ==
              LITRYN_OK);
    }
    return true;
}

/* A cold session over the warm one's bytes of both files: the same facts. */
static bool tools_warm_equals_cold(litryn_editor_session *s, bool within,
                                   test_allocator_state *memory)
{
    char own[8192];
    char other[8192];
    CHECK(both_files(s, within, own, other, sizeof(own)));
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), within ? 44 : 42,
                                                  &policy, own, strlen(own), NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, within ? "book.litryn" : "ch/one.litryn",
                                               other, strlen(other)) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, "images/p.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    if (within)
    {
        CHECK(litryn_editor_session_book_context(cold, "book.litryn", "ch/one.litryn") ==
              LITRYN_OK);
    }
    litryn_vector warm = {0};
    litryn_vector expected = {0};
    CHECK(facts_of(s, &warm) && facts_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    return true;
}

/* `#N` of the nth node of a kind standing in the session's own file or the other's. */
static bool tools_node(litryn_editor_session *s, litryn_publishing_node_kind kind, bool own,
                       size_t nth, char out[KEY])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &v) == LITRYN_OK);
    memset(out, 0, KEY);
    for (size_t i = 0; i < v.node_count && !out[0]; ++i)
    {
        if (v.nodes[i].kind == kind && (v.nodes[i].whole.source_entry == 0) == own && !nth--)
        {
            snprintf(out, KEY, "#%zu", i);
        }
    }
    litryn_publishing_report_destroy(&graph);
    CHECK(out[0]);
    return true;
}

/* A request and the names it holds; tools_names points q at them, wherever the request was
 * copied. */
typedef struct
{
    litryn_publishing_tree_request q;
    char id[KEY], target[KEY], name[KEY];
    const char *ids[1];
    litryn_publishing_image image;
    char image_id[KEY], image_page[KEY];
    bool image_command;
    litryn_publishing_image_operation operation;
    litryn_quantity_length window[4];
} tools_request;

/* The request's names, pointed at where the request now is. */
static void tools_names(tools_request *t)
{
    t->ids[0] = t->id;
    t->q.ids = t->ids;
    t->q.target = t->target;
    t->q.name = t->name;
}

/* Runs one request; `own_has` (spelled) is what the own file holds after it commits and
 * `other_has` what the other file does (NULL: unchanged); with `own_has` NULL it refuses
 * `refusal`. Every file's bytes are checked either way; a commit is warm equal to cold and one
 * Undo restores every file. */
static bool tools_row(litryn_editor_session *s, bool within, test_allocator_state *memory,
                      tools_request *t, const char *own_has, const char *other_has,
                      litryn_publishing_tree_refusal refusal)
{
    char own[8192];
    char held[8192];
    CHECK(both_files(s, within, own, held, sizeof(own)));
    litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                               .revision = litryn_editor_session_state(s).revision};
    if (t->image_command)
    {
        c.kind = LITRYN_EDITOR_IMAGE;
        c.image = &t->image;
        c.image_operation = t->operation;
        memcpy(c.image_window, t->window, sizeof(c.image_window));
        if (t->operation == LITRYN_PUBLISHING_IMAGE_CREATE)
        {
            c.text = (const char *)test_png_bytes; /* The file the tool acquired. */
            c.length = sizeof(test_png_bytes);
        }
    }
    else
    {
        tools_names(t);
        c.kind = LITRYN_EDITOR_PAGE_TREE;
        c.tree = &t->q;
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
    char own_after[8192];
    char held_after[8192];
    CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
    char want[256];
    char want_other[256];
    tools_spell(own_has ? own_has : "", within, want, sizeof(want));
    tools_spell(other_has ? other_has : "", within, want_other, sizeof(want_other));
    if ((own_has != NULL) != (receipt.status == LITRYN_OK) ||
        (own_has && !strstr(own_after, want)) || (other_has && !strstr(held_after, want_other)) ||
        (!own_has && receipt.tree_refusal != refusal))
    {
        fprintf(stderr, "tools within %d action %d: status %d refusal %d\n%s\n--\n%s\n", within,
                (int)t->q.action, (int)receipt.status, (int)receipt.tree_refusal, own_after,
                held_after);
    }
    if (!own_has)
    {
        CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
              receipt.tree_refusal == refusal && !strcmp(own, own_after) &&
              !strcmp(held, held_after));
        return true;
    }
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed && strstr(own_after, want));
    CHECK(other_has ? strstr(held_after, want_other) != NULL : !strcmp(held, held_after));
    CHECK(tools_warm_equals_cold(s, within, memory));
    const litryn_editor_command undo = {.sequence = litryn_editor_session_sequence(s) + 1,
                                        .revision = litryn_editor_session_state(s).revision,
                                        .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
    CHECK(!strcmp(own, own_after) && !strcmp(held, held_after));
    return true;
}

/* Redo of the last step undone, a rename: each file holds its two new spellings and the old
 * name (spelled) nowhere; warm equal to cold; Undo then restores both files. */
static bool tools_replayed(litryn_editor_session *s, bool within, test_allocator_state *memory,
                           const char *old, const char *const own_has[2],
                           const char *const other_has[2])
{
    char own[8192];
    char held[8192];
    char gone[64];
    tools_spell(old, within, gone, sizeof(gone));
    CHECK(both_files(s, within, own, held, sizeof(own)));
    litryn_editor_receipt receipt;
    for (int step = 0; step < 2; ++step)
    {
        const litryn_editor_command replay = {.sequence = litryn_editor_session_sequence(s) + 1,
                                              .revision = litryn_editor_session_state(s).revision,
                                              .kind =
                                                  step ? LITRYN_EDITOR_UNDO : LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &replay, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        char own_after[8192];
        char held_after[8192];
        CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
        CHECK(step ? !strcmp(own, own_after) && !strcmp(held, held_after)
                   : strstr(own_after, own_has[0]) && strstr(own_after, own_has[1]) &&
                         strstr(held_after, other_has[0]) && strstr(held_after, other_has[1]) &&
                         !strstr(own_after, gone) && !strstr(held_after, gone));
        CHECK(tools_warm_equals_cold(s, within, memory));
    }
    return true;
}

static tools_request tools_tree(litryn_publishing_tree_action_kind action, const char *id,
                                bool within)
{
    tools_request t = {.q = {.action = action, .count = id ? 1 : 0}};
    if (id)
    {
        tools_spell(id, within, t.id, sizeof(t.id));
    }
    return t;
}

/* Ungroup, a composition field, the mask tool, an outline materialized, a master page, a
 * decoration detached, the image tools and image edits on the session's own records commit in
 * its file, warm equal to cold, the other file unchanged, and on the other file's refuse
 * `included` with every file unchanged. An artwork or outline of the session's own renamed
 * renames its uses, decorations, masks and clips in the other file too, one book transaction
 * that Undo and Redo replay over both files; one a figure of the other file pictures refuses
 * `referenced`. Both ways. */
static bool page_tree_tools_both_ways(void)
{
    test_allocator_state memory = {0};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_quantity_length inch = {.absolute = {1, 1, false}, .em = {0, 1, false}};
    const litryn_publishing_tree_refusal included = LITRYN_PUBLISHING_TREE_INCLUDED;
    (void)test_png_digest; /* The image rows need native raster. */
    for (int within = 0; within < 2; ++within)
    {
        litryn_editor_session *s = NULL;
        CHECK(tools_session(within, &memory, &s));
        for (int own = 1; own >= 0; --own)
        {
            /* Ungroup, a field, the mask tool on the first group of a file. */
            tools_request t = tools_tree(LITRYN_PUBLISHING_TREE_UNGROUP, NULL, within);
            t.q.count = 1;
            CHECK(tools_node(s, LITRYN_PUBLISHING_NODE_GROUP, own, 0, t.id));
            CHECK(tools_row(s, within, &memory, &t,
                            own ? "a6){\\rectangle(x: 1in, y: 1in, width: 1in" : NULL, NULL,
                            included));
            t.q.action = LITRYN_PUBLISHING_TREE_SET;
            t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
            t.q.ratio[0] = (litryn_quantity_rational){1, 2, false};
            CHECK(tools_row(s, within, &memory, &t, own ? "\\group(opacity: 50%, x: 1in" : NULL,
                            NULL, included));
            t.q.action = LITRYN_PUBLISHING_TREE_MASK;
            tools_spell("!mark", within, t.name, sizeof(t.name));
            CHECK(tools_row(s, within, &memory, &t,
                            own ? "\\group(mask: !mark, x: 1in, y: 1in)" : NULL, NULL, included));
            /* An outline materialized in its `\let`. */
            t = tools_tree(LITRYN_PUBLISHING_TREE_MATERIALIZE, own ? "?clip" : "!clip", within);
            CHECK(tools_row(s, within, &memory, &t, own ? "\\let(?clip: \\path{" : NULL, NULL,
                            included));
            /* A master page: a page's content copied onto another; both must be the own. */
            t = tools_tree(LITRYN_PUBLISHING_TREE_PAGE_COPY, own ? "?page" : "!page", within);
            tools_spell("?blank", within, t.target, sizeof(t.target));
            CHECK(tools_row(s, within, &memory, &t,
                            own ? "decorations: [?mark]){\n  \\group(x: 1in, y: 1in){" : NULL, NULL,
                            included));
            t = tools_tree(LITRYN_PUBLISHING_TREE_PAGE_COPY, "?page", within);
            tools_spell(own ? "?page" : "!blank", within, t.target, sizeof(t.target));
            CHECK(tools_row(s, within, &memory, &t, NULL, NULL,
                            own ? LITRYN_PUBLISHING_TREE_DUPLICATE : included));
            /* A decoration detached: the artwork's content on its page, the list emptied. */
            t = tools_tree(LITRYN_PUBLISHING_TREE_DETACH, NULL, within);
            tools_spell(own ? "?blank" : "!blank", within, t.target, sizeof(t.target));
            tools_spell(own ? "?mark" : "!mark", within, t.name, sizeof(t.name));
            CHECK(tools_row(s, within, &memory, &t,
                            own ? "decorations: none){\n  \\rectangle(x: 0in, y: 0in" : NULL, NULL,
                            included));
#if LITRYN_NATIVE_RASTER
            /* The image tools: a crop wraps the image in its group, its window in page
             * coordinates. */
            t = (tools_request){.image_command = true, .operation = LITRYN_PUBLISHING_IMAGE_CROP};
            CHECK(tools_node(s, LITRYN_PUBLISHING_NODE_IMAGE, own, 0, t.image_id));
            t.image.id = t.image_id;
            t.image.page_id = "";
            const litryn_quantity_length four = {.absolute = {4, 1, false}, .em = {0, 1, false}};
            const litryn_quantity_length half = {.absolute = {1, 2, false}, .em = {0, 1, false}};
            t.image.lengths[0] = inch;
            t.image.lengths[1] = four;
            t.image.lengths[2] = inch;
            t.image.lengths[3] = zero;
            t.window[0] = inch;
            t.window[1] = four;
            t.window[2] = half;
            t.window[3] = half;
            CHECK(tools_row(s, within, &memory, &t, own ? "clip: bounds){" : NULL, NULL, included));
            /* A new image on a page: the file the document names for its bytes. */
            t = (tools_request){.image_command = true,
                                .operation = LITRYN_PUBLISHING_IMAGE_CREATE,
                                .image = {.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET}};
            tools_spell(own ? "?page" : "!page", within, t.image_page, sizeof(t.image_page));
            t.image.page_id = t.image_page;
            t.image.id = t.image.id ? t.image.id : "";
            memcpy(t.image.digest, test_png_digest, sizeof(t.image.digest));
            t.image.lengths[0] = t.image.lengths[1] = inch;
            t.image.lengths[2] =
                (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
            t.image.lengths[3] = zero;
            CHECK(tools_row(s, within, &memory, &t, own ? "y: 72pt, width: 144pt" : NULL, NULL,
                            included));
            /* The image's own record moved: its x written, its page the own one. */
            t = (tools_request){.image_command = true,
                                .operation = LITRYN_PUBLISHING_IMAGE_UPDATE,
                                .image = {.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET}};
            CHECK(tools_node(s, LITRYN_PUBLISHING_NODE_IMAGE, own, 0, t.image_id));
            t.image.id = t.image_id;
            t.image.page_id = "";
            tools_spell(own ? "?page" : "!page", within, t.image_page, sizeof(t.image_page));
            t.image.page_id = t.image_page;
            t.image.id = t.image.id ? t.image.id : "";
            memcpy(t.image.digest, test_png_digest, sizeof(t.image.digest));
            t.image.lengths[0] =
                (litryn_quantity_length){.absolute = {3, 1, false}, .em = {0, 1, false}};
            t.image.lengths[1] = four;
            t.image.lengths[2] = inch;
            t.image.lengths[3] = zero;
            CHECK(tools_row(s, within, &memory, &t, own ? "\"images/p.png\", x: 3in" : NULL, NULL,
                            included));
#endif
        }
        /* Renamed with its references in the other file: the artwork's decoration here, its use
         * and mask there; the outline's clip there. */
        tools_request t = tools_tree(LITRYN_PUBLISHING_TREE_RENAME, "?mark", within);
        strcpy(t.name, "renamed");
        CHECK(tools_row(s, within, &memory, &t, "decorations: [renamed]",
                        "\\renamed(x: 1in, y: 2in)", included));
        /* Each allocation of the transaction failing in turn changes no file and no history. */
        {
            char own[8192];
            char held[8192];
            CHECK(both_files(s, within, own, held, sizeof(own)));
            const size_t steps = litryn_editor_session_history(s).steps;
            bool committed = false;
            for (size_t k = 1; k < 8000 && !committed; ++k)
            {
                tools_names(&t);
                const litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                                 .revision =
                                                     litryn_editor_session_state(s).revision,
                                                 .kind = LITRYN_EDITOR_PAGE_TREE,
                                                 .tree = &t.q};
                litryn_editor_receipt receipt = {0};
                memory.fail_on_attempt = memory.attempts + k;
                const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
                memory.fail_on_attempt = 0;
                CHECK(!memory.metadata_error);
                committed = r == LITRYN_OK && receipt.update.committed;
                char own_after[8192];
                char held_after[8192];
                CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
                CHECK(committed ? strcmp(own, own_after) && strcmp(held, held_after)
                                : !strcmp(own, own_after) && !strcmp(held, held_after) &&
                                      litryn_editor_session_history(s).steps == steps);
            }
            CHECK(committed);
            const litryn_editor_command undo = {.sequence = litryn_editor_session_sequence(s) + 1,
                                                .revision = litryn_editor_session_state(s).revision,
                                                .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.update.committed);
            CHECK(tools_warm_equals_cold(s, within, &memory));
        }
        /* Redo replays both files, the old name gone from both; Undo again restores both. */
        CHECK(tools_replayed(s, within, &memory, "?mark",
                             (const char *[]){"\\artwork(renamed){", "decorations: [renamed]"},
                             (const char *[]){"\\group(mask: renamed)", "\\renamed(x: 1in"}));
        t = tools_tree(LITRYN_PUBLISHING_TREE_RENAME, "?clip", within);
        strcpy(t.name, "renamed");
        CHECK(tools_row(s, within, &memory, &t, "\\let(renamed: \\union{", "\\group(clip: renamed)",
                        included));
        CHECK(tools_replayed(s, within, &memory, "?clip",
                             (const char *[]){"\\let(renamed: \\union{", "\\let(renamed:"},
                             (const char *[]){"\\group(clip: renamed)", "clip: renamed"}));
        /* Pictured by the other file's figure, in story text the graph does not index. */
        t = tools_tree(LITRYN_PUBLISHING_TREE_RENAME, "?fig", within);
        strcpy(t.name, "renamed");
        CHECK(tools_row(s, within, &memory, &t, NULL, NULL, LITRYN_PUBLISHING_TREE_REFERENCED));
        /* Another file's declarations are renamed in their own session. */
        t = tools_tree(LITRYN_PUBLISHING_TREE_RENAME, "!mark", within);
        strcpy(t.name, "renamed");
        CHECK(tools_row(s, within, &memory, &t, NULL, NULL, included));
        t = tools_tree(LITRYN_PUBLISHING_TREE_RENAME, "!clip", within);
        strcpy(t.name, "renamed");
        CHECK(tools_row(s, within, &memory, &t, NULL, NULL, included));
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Captions' counter style is chosen as every counted kind's is: the chapter's `for: \\caption` is
 * the book's, so in the main file's session its separator refuses `included` with both files kept,
 * and in the chapter's session it commits. */
static bool caption_counter_both_ways(void)
{
    for (int within = 0; within < 2; ++within)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(kinds_session(within, &memory, &s) == LITRYN_OK);
        litryn_vector first = {0}; /* Grants trust, as facts_of does. */
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
        char own[8192];
        char held[8192];
        CHECK(both_files(s, within, own, held, sizeof(own)));
        const litryn_editor_command c = {.sequence = 200,
                                         .revision = litryn_editor_session_state(s).revision,
                                         .kind = LITRYN_EDITOR_COUNTER_STYLE,
                                         .style = "",
                                         .furniture_field = 8,
                                         .paragraph_choice = 4,
                                         .text = " - ",
                                         .length = 3};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        char own_after[8192];
        char held_after[8192];
        CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
        if (within)
        {
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(strstr(own_after, "label-separator: \" - \"") && !strcmp(held, held_after));
        }
        else
        {
            CHECK(receipt.status != LITRYN_OK &&
                  receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                  !receipt.update.committed && !strcmp(own, own_after) &&
                  !strcmp(held, held_after));
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool audited_kinds_both_ways(void)
{
    CHECK(kinds_both_ways(false) && kinds_both_ways(true) && caption_counter_both_ways() &&
          non_printing_both_ways() && empty_paragraph_both_ways() && paragraph_fields_both_ways() &&
          text_commands_both_ways() && font_added_in_own_file() && new_objects_both_ways() &&
          new_pages_both_ways() && new_page_copies_own_decorations() && page_order_both_ways() &&
          fit_both_ways() && page_tree_both_ways() && page_tree_tools_both_ways());
    puts("PASS every audited kind both ways in a book: the session's own record commits warm "
         "equal to cold, the other file's refuses included with every file unchanged");
    return true;
}

/* The book-level transaction: a label of the session's own file renamed with every
 * reference to it in the book's other files, one commit and one Undo step; another file's label
 * refuses `included`; a failure at any allocation changes no file, no generation and no history;
 * Undo and Redo restore every file, and refuse with nothing changed once a file it touched was
 * supplied anew; the same from the chapter's own session within its book. */
static const char rename_chapter[] = "\\paginate(river){\n"
                                     "\\heading(weir, level: 1){The weir}\n"
                                     "\n"
                                     "Below the weir, as \\ref(intro) said.\n"
                                     "}\n";
static const char rename_second[] = "\\paginate(estuary){\n"
                                    "\\heading(tide, level: 1){The tide}\n"
                                    "\n"
                                    "After \\ref(intro) and \\ref(weir), the tide.\n"
                                    "}\n";

typedef struct book_bytes
{
    char own[4096];
    char other[4096];  /* The bank's first file. */
    char second[4096]; /* Its second: ch/two in both sessions. */
    litryn_u64 generation;
    litryn_source_history_info history;
} book_bytes;

static bool book_bytes_of(litryn_editor_session *s, book_bytes *out)
{
    *out = (book_bytes){0};
    CHECK(both_files(s, false, out->own, out->other, sizeof(out->own)));
    litryn_vector held = {0};
    litryn_live_resource file;
    CHECK(litryn_editor_session_library_get(s, 1, &held, &file) == LITRYN_OK);
    CHECK(held.length < sizeof(out->second));
    memcpy(out->second, held.data, held.length);
    out->second[held.length] = 0;
    litryn_vector_destroy(&held);
    out->generation = litryn_editor_session_files_generation(s);
    out->history = litryn_editor_session_history(s);
    return true;
}

static bool book_bytes_same(litryn_editor_session *s, const book_bytes *before)
{
    book_bytes now;
    CHECK(book_bytes_of(s, &now));
    CHECK(!strcmp(now.own, before->own) && !strcmp(now.other, before->other) &&
          !strcmp(now.second, before->second) && now.generation == before->generation &&
          now.history.steps == before->history.steps &&
          now.history.cursor == before->history.cursor &&
          now.history.content == before->history.content &&
          now.history.storage_bytes == before->history.storage_bytes);
    return true;
}

static litryn_editor_receipt rename_in(litryn_editor_session *s, const char *from, const char *to)
{
    litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = LITRYN_EDITOR_LABEL_RENAME,
                               .text = to,
                               .length = strlen(to)};
    c.style = from;
    litryn_editor_receipt receipt = {.status = LITRYN_ERROR_INVALID_ARGUMENT};
    if (litryn_editor_session_execute(s, &c, &receipt) != LITRYN_OK)
    {
        receipt.status = LITRYN_ERROR_OUT_OF_MEMORY;
        receipt.update.committed = false;
    }
    return receipt;
}

static litryn_editor_receipt replay_in(litryn_editor_session *s, bool redo)
{
    litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = redo ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt = {.status = LITRYN_ERROR_INVALID_ARGUMENT};
    if (litryn_editor_session_execute(s, &c, &receipt) != LITRYN_OK)
    {
        receipt.status = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    return receipt;
}

/* Every occurrence of `from` replaced by `to`. */
static void replaced(const char *text, const char *from, const char *to, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = text; *p && at + 1 < size;)
    {
        if (!strncmp(p, from, strlen(from)))
        {
            at += (size_t)snprintf(out + at, size - at, "%s", to);
            p += strlen(from);
        }
        else
        {
            out[at++] = *p++;
        }
    }
    out[at < size ? at : size - 1] = 0;
}

static bool rename_session(bool within, test_allocator_state *memory, litryn_editor_session **out)
{
    if (!within)
    {
        return open_book(main_file, rename_chapter, rename_second, memory, out) == LITRYN_OK;
    }
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), 43, &policy,
                                                  rename_chapter, strlen(rename_chapter), NULL, 0,
                                                  NULL, out) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(*out, "book.litryn", main_file, strlen(main_file)) ==
              LITRYN_OK &&
          litryn_editor_session_library_supply(*out, "ch/two.litryn", rename_second,
                                               strlen(rename_second)) == LITRYN_OK &&
          litryn_editor_session_book_context(*out, "book.litryn", "ch/one.litryn") == LITRYN_OK);
    return true;
}

/* A cold session over both files' current bytes has the warm one's facts. */
static bool rename_warm_equals_cold(litryn_editor_session *s, bool within,
                                    test_allocator_state *memory)
{
    book_bytes now;
    CHECK(book_bytes_of(s, &now));
    litryn_live_policy policy = session_policy();
    litryn_editor_session *cold = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), within ? 43 : 42,
                                                  &policy, now.own, strlen(now.own), NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, within ? "book.litryn" : "ch/one.litryn",
                                               now.other, strlen(now.other)) == LITRYN_OK &&
          litryn_editor_session_library_supply(cold, "ch/two.litryn", now.second,
                                               strlen(now.second)) == LITRYN_OK);
    if (within)
    {
        CHECK(litryn_editor_session_book_context(cold, "book.litryn", "ch/one.litryn") ==
              LITRYN_OK);
    }
    litryn_vector warm = {0};
    litryn_vector expected = {0};
    CHECK(facts_of(s, &warm) && facts_of(cold, &expected));
    CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_vector_destroy(&expected);
    litryn_editor_session_destroy(cold);
    return true;
}

static bool rename_both_ways(bool within)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(rename_session(within, &memory, &s));
    const char *own_label = within ? "weir" : "intro";
    const char *other_label = within ? "intro" : "weir";
    const char *renamed = within ? "falls" : "start";
    const char *own_text = within ? rename_chapter : main_file;
    const char *other_text = within ? main_file : rename_chapter;
    book_bytes original;
    CHECK(rename_warm_equals_cold(s, within, &memory)); /* Trusts and prepares. */
    CHECK(book_bytes_of(s, &original));
    CHECK(!strcmp(original.own, own_text) && !strcmp(original.other, other_text));
    /* Another file's label is renamed in its own session. */
    litryn_editor_receipt receipt = rename_in(s, other_label, "elsewhere");
    CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
          receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED);
    CHECK(book_bytes_same(s, &original));
    /* A name the book already declares refuses: the check is book-wide. */
    receipt = rename_in(s, own_label, other_label);
    CHECK(receipt.status != LITRYN_OK && !receipt.update.committed);
    CHECK(book_bytes_same(s, &original));
    /* Each allocation of the transaction failing in turn changes nothing observable. */
    bool committed = false;
    for (size_t k = 1; k < 4000 && !committed; ++k)
    {
        memory.fail_on_attempt = memory.attempts + k;
        receipt = rename_in(s, own_label, renamed);
        memory.fail_on_attempt = 0;
        committed = receipt.update.committed;
        CHECK(!memory.metadata_error);
        if (!committed)
        {
            CHECK(book_bytes_same(s, &original));
        }
    }
    CHECK(committed);
    char own_after[4096];
    char other_after[4096];
    char from[32];
    char to[32];
    snprintf(from, sizeof(from), "(%s", own_label);
    snprintf(to, sizeof(to), "(%s", renamed);
    replaced(own_text, from, to, own_after, sizeof(own_after));
    replaced(other_text, from, to, other_after, sizeof(other_after));
    char second_after[4096];
    replaced(rename_second, from, to, second_after, sizeof(second_after));
    /* Both other files refer to it. */
    CHECK(strcmp(other_after, other_text) && strcmp(second_after, rename_second));
    book_bytes after;
    CHECK(book_bytes_of(s, &after));
    CHECK(!strcmp(after.own, own_after) && !strcmp(after.other, other_after) &&
          !strcmp(after.second, second_after));
    CHECK(after.history.cursor == original.history.cursor + 1 &&
          after.generation != original.generation);
    CHECK(rename_warm_equals_cold(s, within, &memory));
    /* One Undo restores both files, one Redo renames both again. */
    receipt = replay_in(s, false);
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    book_bytes undone;
    CHECK(book_bytes_of(s, &undone));
    CHECK(!strcmp(undone.own, own_text) && !strcmp(undone.other, other_text) &&
          !strcmp(undone.second, rename_second));
    CHECK(rename_warm_equals_cold(s, within, &memory));
    receipt = replay_in(s, true);
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(book_bytes_of(s, &after));
    CHECK(!strcmp(after.own, own_after) && !strcmp(after.other, other_after) &&
          !strcmp(after.second, second_after));
    /* The same sequence again is a replayed receipt, never a second application. */
    {
        litryn_editor_command again = {.sequence = litryn_editor_session_sequence(s),
                                       .revision = litryn_editor_session_state(s).revision - 1,
                                       .kind = LITRYN_EDITOR_REDO};
        litryn_editor_receipt same;
        (void)litryn_editor_session_execute(s, &again, &same);
        CHECK(book_bytes_same(s, &after));
    }
    /* The other file supplied anew since: Undo refuses and changes nothing. */
    char changed[4200];
    CHECK(snprintf(changed, sizeof(changed), "%s-- A comment added elsewhere.\n", other_after) <
          (int)sizeof(changed));
    CHECK(litryn_editor_session_library_supply(s, within ? "book.litryn" : "ch/one.litryn", changed,
                                               strlen(changed)) == LITRYN_OK);
    book_bytes resupplied;
    CHECK(book_bytes_of(s, &resupplied));
    receipt = replay_in(s, false);
    CHECK(receipt.status != LITRYN_OK && !receipt.update.committed);
    CHECK(book_bytes_same(s, &resupplied));
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    return true;
}

/* A book of 300 files, past any fixed table of a book's files (DEVELOPMENT "No artificial
 * limits"): it composes, and the main file's label renamed follows into every chapter's
 * reference in one commit, which one Undo takes back from all of them. */
static bool wide_book(void)
{
    enum
    {
        CHAPTERS = 300
    };

    static char main_text[CHAPTERS * 32 + 64];
    size_t used = (size_t)snprintf(main_text, sizeof(main_text),
                                   "\\paginate(lead){\\heading(intro){Intro}}\n");
    for (int k = 0; k < CHAPTERS; ++k)
    {
        used += (size_t)snprintf(main_text + used, sizeof(main_text) - used,
                                 "\\include(\"ch/c%d.litryn\")\n", k);
    }
    CHECK(used < sizeof(main_text));
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 42, &policy, main_text,
                                                  strlen(main_text), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    for (int k = 0; k < CHAPTERS; ++k)
    {
        char path[32], bytes[64];
        snprintf(path, sizeof(path), "ch/c%d.litryn", k);
        snprintf(bytes, sizeof(bytes), "\\paginate(p%d){See \\ref(intro).}\n", k);
        CHECK(litryn_editor_session_library_supply(s, path, bytes, strlen(bytes)) == LITRYN_OK);
    }
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    for (int pass = 0; pass < 2; ++pass)
    {
        const litryn_editor_receipt receipt =
            pass ? replay_in(s, false) : rename_in(s, "intro", "start");
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        const char *want = pass ? "\\ref(intro)" : "\\ref(start)";
        size_t following = 0;
        for (size_t i = 0; i < CHAPTERS; ++i)
        {
            litryn_vector held = {0};
            litryn_live_resource file;
            CHECK(litryn_editor_session_library_get(s, i, &held, &file) == LITRYN_OK);
            for (size_t at = 0; at + strlen(want) <= held.length; ++at)
            {
                if (!memcmp((const char *)held.data + at, want, strlen(want)))
                {
                    ++following;
                    break;
                }
            }
            litryn_vector_destroy(&held);
        }
        CHECK(following == CHAPTERS);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    }
    litryn_editor_session_destroy(s);
    puts("PASS a book of 300 files composes, and a label renamed follows into all of them and "
         "back in one step");
    return true;
}

static bool label_rename_across_files(void)
{
    CHECK(rename_both_ways(false) && rename_both_ways(true) && wide_book());
    puts("PASS a label renamed in a book: its references in every file follow in one commit and "
         "one Undo step, warm equal to cold, unobservable on failure, refused once a file changed");
    return true;
}

/* Delete in a book (PUBLISHING "Layers", Delete; LANGUAGE §7): a frame of the session's own file
 * that a story of another file lists is deleted with its entry in that `through:` list, one book
 * transaction and one Undo step, the list kept as it is spelled (compact or spaced), emptied when
 * it named that frame alone (the story's text stays, unplaced); a deletion touching a story of
 * each file edits both; a comment inside the other file's list refuses `comment` and another
 * file's frame refuses `included`, every file unchanged. Undo and Redo restore and repeat both
 * files, warm equal to cold with and without plans and pages reused and verified; a failure at
 * any allocation changes nothing; Undo refuses once the other file was supplied anew. Both
 * ways. */
static const char delete_main[] =
    "\\page(cover, size: a6){\\frame(m1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
    "\\frame(m2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n"
    "\\frame(m3, x: 10mm, y: 50mm, width: 60mm, height: 8mm)\n"
    "\\frame(m4, x: 10mm, y: 70mm, width: 60mm, height: 8mm)}\n"
    "\\story(tale, through: [m1, c3]){Tale.}\n"
    "\\include(\"ch/one.litryn\")\n";
static const char delete_chapter[] =
    "\\page(plate, size: a6){\\frame(c1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
    "\\frame(c2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n"
    "\\frame(c3, x: 10mm, y: 50mm, width: 60mm, height: 8mm)\n"
    "\\frame(c4, x: 10mm, y: 70mm, width: 60mm, height: 8mm)}\n"
    "\\story(cross,through:[c1,m2,c2]){Cross.}\n"
    "\\story(solo, through: [m3]){Solo.}\n"
    "\\story(noted, through: [c4, -- kept\n"
    "m4]){Noted.}\n";

typedef struct
{
    const char *ids[2];
    /* Each file's spans removed or replaced, as {from, to} pairs; from NULL: refused. */
    const char *own[3][2];
    const char *other[2][2];
    litryn_publishing_tree_refusal refusal; /* When refused. */
} delete_row;

static void edited(const char *text, const char *const (*spans)[2], size_t count, char *out,
                   size_t size)
{
    snprintf(out, size, "%s", text);
    for (size_t i = 0; i < count && spans[i][0]; ++i)
    {
        char next[4096];
        replaced(out, spans[i][0], spans[i][1], next, sizeof(next));
        snprintf(out, size, "%s", next);
    }
}

static litryn_editor_receipt delete_in(litryn_editor_session *s, const char *const *ids)
{
    litryn_publishing_tree_request q = {.action = LITRYN_PUBLISHING_TREE_DELETE, .ids = ids};
    while (q.count < 2 && ids[q.count])
    {
        ++q.count;
    }
    litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = LITRYN_EDITOR_PAGE_TREE,
                               .tree = &q};
    litryn_editor_receipt receipt = {.status = LITRYN_ERROR_INVALID_ARGUMENT};
    if (litryn_editor_session_execute(s, &c, &receipt) != LITRYN_OK)
    {
        receipt.status = LITRYN_ERROR_OUT_OF_MEMORY;
        receipt.update.committed = false;
    }
    return receipt;
}

static bool delete_session(bool within, const litryn_live_policy *policy,
                           test_allocator_state *memory, litryn_editor_session **out)
{
    const char *own = within ? delete_chapter : delete_main;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), within ? 44 : 42,
                                                  policy, own, strlen(own), NULL, 0, NULL,
                                                  out) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(
              *out, within ? "book.litryn" : "ch/one.litryn", within ? delete_main : delete_chapter,
              strlen(within ? delete_main : delete_chapter)) == LITRYN_OK);
    if (within)
    {
        CHECK(litryn_editor_session_book_context(*out, "book.litryn", "ch/one.litryn") ==
              LITRYN_OK);
    }
    return true;
}

static bool delete_both_ways(bool within, bool reuse)
{
    static const delete_row main_rows[] = {
        /* The chapter's compact list loses m2. */
        {{"m2"},
         {{"\\frame(m2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n", ""}},
         {{"[c1,m2,c2]", "[c1,c2]"}},
         0},
        /* A story of each file: the main file's spaced list and the chapter's compact one. */
        {{"m1", "m2"},
         {{"{\\frame(m1, x: 10mm, y: 10mm, width: 60mm, height: 8mm)\n"
           "\\frame(m2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n",
           "{\n"},
          {"[m1, c3]", "c3"}},
         {{"[c1,m2,c2]", "[c1,c2]"}},
         0},
        /* The chapter's story named m3 alone: its list is emptied, its text stays. */
        {{"m3"},
         {{"\\frame(m3, x: 10mm, y: 50mm, width: 60mm, height: 8mm)\n", ""}},
         {{"through: [m3]", "through: []"}},
         0},
        {{"m4"}, {{NULL}}, {{NULL}}, LITRYN_PUBLISHING_TREE_COMMENT},
        {{"c1"}, {{NULL}}, {{NULL}}, LITRYN_PUBLISHING_TREE_INCLUDED},
    };
    static const delete_row chapter_rows[] = {
        /* The main file's spaced list loses c3. */
        {{"c3"},
         {{"\\frame(c3, x: 10mm, y: 50mm, width: 60mm, height: 8mm)\n", ""}},
         {{"[m1, c3]", "m1"}},
         0},
        /* Its own story naming the main file's frame keeps it. */
        {{"c2"},
         {{"\\frame(c2, x: 10mm, y: 30mm, width: 60mm, height: 8mm)\n", ""},
          {"[c1,m2,c2]", "[c1,m2]"}},
         {{NULL}},
         0},
        {{"m1"}, {{NULL}}, {{NULL}}, LITRYN_PUBLISHING_TREE_INCLUDED},
    };
    const delete_row *rows = within ? chapter_rows : main_rows;
    const size_t count = within ? sizeof(chapter_rows) / sizeof(*chapter_rows)
                                : sizeof(main_rows) / sizeof(*main_rows);
    const char *own_text = within ? delete_chapter : delete_main;
    const char *other_text = within ? delete_main : delete_chapter;
    litryn_live_native_policy native = session_native;
    native.reuse_plans = reuse;
    native.verify_pages = reuse;
    if (reuse)
    {
        /* As the editor worker keeps them, each reference proved. */
        native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
        native.retention_allocator = litryn_allocator_system();
    }
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(delete_session(within, &policy, &memory, &s));
    CHECK(kinds_warm_equals_cold(s, within, &memory)); /* Trusts and prepares. */
    char own[4096];
    char other[4096];
    CHECK(both_files(s, within, own, other, sizeof(own)));
    CHECK(!strcmp(own, own_text) && !strcmp(other, other_text));
    for (size_t i = 0; i < count; ++i)
    {
        const delete_row *row = rows + i;
        const litryn_source_history_info history = litryn_editor_session_history(s);
        litryn_editor_receipt receipt;
        if (!i && !within && !reuse)
        {
            /* Each allocation of the transaction failing in turn changes nothing observable. */
            bool committed = false;
            for (size_t k = 1; k < 4000 && !committed; ++k)
            {
                memory.fail_on_attempt = memory.attempts + k;
                receipt = delete_in(s, row->ids);
                memory.fail_on_attempt = 0;
                committed = receipt.update.committed;
                CHECK(!memory.metadata_error);
                if (!committed)
                {
                    char own_now[4096];
                    char other_now[4096];
                    CHECK(both_files(s, within, own_now, other_now, sizeof(own_now)));
                    CHECK(!strcmp(own_now, own) && !strcmp(other_now, other) &&
                          litryn_editor_session_history(s).cursor == history.cursor);
                }
            }
            CHECK(committed);
        }
        else
        {
            receipt = delete_in(s, row->ids);
        }
        char own_after[4096];
        char other_after[4096];
        CHECK(both_files(s, within, own_after, other_after, sizeof(own_after)));
        if (!row->own[0][0])
        {
            if (receipt.status == LITRYN_OK || receipt.tree_refusal != row->refusal)
                fprintf(stderr, "delete within %d row %zu: status %d refusal %d\n", within, i,
                        (int)receipt.status, (int)receipt.tree_refusal);
            CHECK(receipt.status != LITRYN_OK && !receipt.update.committed &&
                  receipt.tree_refusal == row->refusal);
            CHECK(!strcmp(own_after, own) && !strcmp(other_after, other) &&
                  litryn_editor_session_history(s).cursor == history.cursor);
            continue;
        }
        char own_expected[4096];
        char other_expected[4096];
        edited(own, row->own, 3, own_expected, sizeof(own_expected));
        edited(other, row->other, 2, other_expected, sizeof(other_expected));
        if (receipt.status != LITRYN_OK || strcmp(own_after, own_expected) ||
            strcmp(other_after, other_expected))
            fprintf(stderr, "delete within %d row %zu: status %d refusal %d\n%s\n%s\n", within, i,
                    (int)receipt.status, (int)receipt.tree_refusal, own_after, other_after);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(!strcmp(own_after, own_expected) && !strcmp(other_after, other_expected));
        CHECK(litryn_editor_session_history(s).cursor == history.cursor + 1);
        CHECK(kinds_warm_equals_cold(s, within, &memory));
        /* One Undo restores both files, one Redo deletes from both again. */
        receipt = replay_in(s, false);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(both_files(s, within, own_after, other_after, sizeof(own_after)));
        CHECK(!strcmp(own_after, own) && !strcmp(other_after, other));
        CHECK(kinds_warm_equals_cold(s, within, &memory));
        receipt = replay_in(s, true);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(both_files(s, within, own_after, other_after, sizeof(own_after)));
        CHECK(!strcmp(own_after, own_expected) && !strcmp(other_after, other_expected));
        CHECK(kinds_warm_equals_cold(s, within, &memory));
        receipt = replay_in(s, false);
        CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    }
    /* Deleted again, then the other file supplied anew: Undo refuses and changes nothing. */
    litryn_editor_receipt receipt = delete_in(s, rows[0].ids);
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    char own_after[4096];
    char other_after[4096];
    CHECK(both_files(s, within, own_after, other_after, sizeof(own_after)));
    char changed[4200];
    CHECK(snprintf(changed, sizeof(changed), "%s-- A comment added elsewhere.\n", other_after) <
          (int)sizeof(changed));
    CHECK(litryn_editor_session_library_supply(s, within ? "book.litryn" : "ch/one.litryn", changed,
                                               strlen(changed)) == LITRYN_OK);
    receipt = replay_in(s, false);
    CHECK(receipt.status != LITRYN_OK && !receipt.update.committed);
    char own_now[4096];
    char other_now[4096];
    CHECK(both_files(s, within, own_now, other_now, sizeof(own_now)));
    CHECK(!strcmp(own_now, own_after) && !strcmp(other_now, changed));
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    return true;
}

static bool frame_delete_across_files(void)
{
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        CHECK(delete_both_ways(false, reuse) && delete_both_ways(true, reuse));
    }
    puts("PASS a frame another file's story lists is deleted with its entry there, one commit "
         "and one Undo step, warm equal to cold with and without reuse, refused with a comment");
    return true;
}

/* (11): an included file within its book composes the whole book with its own bytes in place,
 * entry 0 its own; it edits its own content only, warm equal to cold; a main file no longer
 * including it, and a problem in the main file, stand at its start naming that file. */
static bool within_its_book(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_within(main_file, chapter_one, &memory, &s) == LITRYN_OK);
    /* The same paths again change nothing; others refuse. */
    CHECK(litryn_editor_session_book_context(s, "book.litryn", "ch/one.litryn") == LITRYN_OK);
    CHECK(litryn_editor_session_book_context(s, "book.litryn", "ch/two.litryn") != LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    char order[256];
    CHECK(story_order(s, order, sizeof(order)));
    CHECK(!strcmp(order, "opening@1 river@0 estuary@2"));
    /* Its pages and numbers are the book's: as the main file's session composes them. */
    litryn_editor_session *book = NULL;
    CHECK(open_book(main_file, chapter_one, chapter_two, &memory, &book) == LITRYN_OK);
    size_t stories = 0, book_stories = 0;
    unsigned entries = 0, book_entries = 0;
    CHECK(page_count(s, &stories, &entries) == page_count(book, &book_stories, &book_entries) &&
          stories == book_stories && entries == 7u);
    litryn_editor_session_destroy(book);
    /* Its own story has edit targets (its heading's text after the book's number "1 "). */
    CHECK(story_starts(s) == 0); /* Its own story only. */
    litryn_vector granted = {0};
    CHECK(facts_of(s, &granted));
    litryn_vector_destroy(&granted);
    litryn_u64 sequence = 100;
    litryn_editor_receipt receipt;
    litryn_editor_command identity = {.sequence = sequence++,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                      .text = "A title",
                                      .length = 7};
    CHECK(litryn_editor_session_execute(s, &identity, &receipt) == LITRYN_OK &&
          receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED && !receipt.update.committed);
    for (int own = 0; own <= 1; ++own)
    {
        const char *id = own ? "river" : "opening";
        litryn_editor_command c = {.sequence = sequence++,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_STORY_COMPOSITION,
                                   .text = id,
                                   .length = strlen(id),
                                   .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                   .composition_amount = LITRYN_COMPOSER_LINE};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        CHECK(own ? receipt.status == LITRYN_OK && receipt.update.committed
                  : receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED &&
                        !receipt.update.committed);
    }
    CHECK(type_first(s, "A", sequence++) && type_first(s, "B", sequence++));
    {
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        char edited[2048];
        CHECK(length < sizeof(edited));
        memcpy(edited, bytes, length);
        edited[length] = 0;
        CHECK(strstr(edited, "BAThe weir") && strstr(edited, "composer:"));
        litryn_vector warm = {0}, expected = {0};
        CHECK(facts_of(s, &warm));
        litryn_editor_session *cold = NULL;
        CHECK(open_within(main_file, edited, &memory, &cold) == LITRYN_OK);
        CHECK(facts_of(cold, &expected));
        CHECK(warm.length == expected.length && !memcmp(warm.data, expected.data, warm.length));
        litryn_vector_destroy(&warm);
        litryn_vector_destroy(&expected);
        litryn_editor_session_destroy(cold);
    }
    /* A problem in the main file (a duplicate id, its id left out): listed at this file's start. */
    char clash[2048];
    CHECK(snprintf(clash, sizeof(clash), "%s\\paginate(river){Again.}\n", main_file) <
          (int)sizeof(clash));
    CHECK(litryn_editor_session_library_supply(s, "book.litryn", clash, strlen(clash)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    {
        litryn_editor_problem listed;
        CHECK(litryn_editor_session_problems_from(s, 0, &listed, 1) == 1 &&
              listed.code == 3000 + LITRYN_PUBLISHING_HINT_ELEMENT_ID && listed.from == 0);
    }
    /* A main file that no longer includes it. */
    static const char alone[] = "\\paginate(opening){Opening.}\n\\include(\"ch/two.litryn\")\n";
    CHECK(litryn_editor_session_library_supply(s, "book.litryn", alone, strlen(alone)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status != LITRYN_OK &&
          report.publishing_hint == LITRYN_PUBLISHING_HINT_BOOK_DETACHED &&
          report.native_origin_start == 0);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS an included file within its book composes the book, edits its own content warm "
         "equal to cold, and locates the book's problems at its start");
    return true;
}

/* `head`, forty ten-byte directories and `tail`: a project path well past 256 bytes. */
static void long_path(char *out, size_t size, const char *head, const char *tail)
{
    size_t at = (size_t)snprintf(out, size, "%s", head);
    for (int i = 0; i < 40 && at < size; ++i)
    {
        at += (size_t)snprintf(out + at, size - at, "segment-%d/", i % 10);
    }
    (void)snprintf(out + at, size - at, "%s", tail);
}

/* The book's own facts from the Dependencies listing: its includes, uses and files. */
static bool listing_names(litryn_editor_session *s, const char *const *paths, size_t count)
{
    litryn_vector listing = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              SIZE_MAX, &listing) == LITRYN_OK);
    CHECK(litryn_vector_append(&listing, "", 1) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        char quoted[1024];
        CHECK(snprintf(quoted, sizeof(quoted), "\"%s\"", paths[i]) < (int)sizeof(quoted));
        CHECK(strstr(listing.data, quoted) != NULL);
    }
    litryn_vector_destroy(&listing);
    return true;
}

/* A project path of any length (LANGUAGE "Limits"): an included file, a library and an image named
 * past 256 bytes compose cold and after an edit, the Dependencies listing names each whole, a
 * refusal in the included file names it whole at its own line, and a session within its book
 * takes main and own paths of that length; every allocation failure on the way is clean. */
static bool long_paths_compose_whole(void)
{
    char chapter[512], library[512], image[512], book_path[512];
    long_path(chapter, sizeof(chapter), "ch/", "one.litryn");
    long_path(library, sizeof(library), "styles/", "house.litryn");
    long_path(image, sizeof(image), "images/", "a.png");
    long_path(book_path, sizeof(book_path), "", "book.litryn");
    CHECK(strlen(chapter) > 400 && strlen(library) > 400 && strlen(image) > 400 &&
          strlen(book_path) > 400);
    static const char house[] = "\\style(lead, font-size: 12pt)\n";
    char main[4096];
    CHECK(
        snprintf(main, sizeof(main),
                 "\\use(house, file: \"%s\")\n"
                 "\\paginate(opening){\n"
                 "\\format(house.lead){Opening} words.\n"
                 "}\n"
                 "\\page(p, width: 5in, height: 5in){\\image(\"%s\", x: 1in, y: 1in, width: 2in)}\n"
                 "\\include(\"%s\")\n",
                 library, image, chapter) < (int)sizeof(main));
    const litryn_live_file files[] = {
        {library, strlen(library), house, sizeof(house) - 1},
        {image, strlen(image), test_png_bytes, sizeof(test_png_bytes)},
        {chapter, strlen(chapter), chapter_one, sizeof(chapter_one) - 1}};
    const char *const named[] = {chapter, library, image};
    litryn_live_policy policy = session_policy();
    /* Cold, then after an edit: whole each time. */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 44, &policy,
                                                      main, strlen(main), files, 3, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        size_t stories = 0;
        unsigned entries = 0;
        const size_t pages = page_count(s, &stories, &entries);
        if (pages < 3 || stories != 2)
        {
            fprintf(stderr, "pages %zu stories %zu entries %u\n", pages, stories, entries);
        }
        CHECK(pages >= 3 && stories == 2);
        CHECK(listing_names(s, named, 3));
        CHECK(type_first(s, "A", 2));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        CHECK(listing_names(s, named, 3));
        /* What is told of a cycle names its files whole: the chapter includes itself. */
        char cycle[1024];
        char chain[2048];
        CHECK(snprintf(cycle, sizeof(cycle), "\\paginate(river){A}\n\\include(\"%s\")\n", chapter) <
              (int)sizeof(cycle));
        CHECK(snprintf(chain, sizeof(chain), "the main file > %s > %s", chapter, chapter) <
              (int)sizeof(chain));
        CHECK(litryn_editor_session_library_supply(s, chapter, cycle, strlen(cycle)) == LITRYN_OK);
        CHECK(left_out_at(s, LITRYN_PUBLISHING_HINT_INCLUDE_CYCLE,
                          (size_t)(strstr(main, "\\include(") - main) + 1, chain));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    /* The chapter's own session within its book: both paths whole. */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        char book[4096];
        CHECK(snprintf(book, sizeof(book), "\\paginate(opening){Opening.}\n\\include(\"%s\")\n",
                       chapter) < (int)sizeof(book));
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 45, &policy,
                                                      chapter_one, sizeof(chapter_one) - 1, NULL, 0,
                                                      NULL, &s) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(s, book_path, book, strlen(book)) == LITRYN_OK);
        CHECK(litryn_editor_session_book_context(s, book_path, chapter) == LITRYN_OK);
        CHECK(litryn_editor_session_book_context(s, book_path, chapter) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        char order[256];
        CHECK(story_order(s, order, sizeof(order)) && !strcmp(order, "opening@1 river@0"));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    /* Allocations failing throughout, spread over every phase: refused whole, nothing left. */
    size_t total = 0;
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 46, &policy,
                                                      main, strlen(main), files, 3, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        litryn_vector listing = {0};
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                                  SIZE_MAX, &listing) == LITRYN_OK);
        litryn_vector_destroy(&listing);
        litryn_editor_session_destroy(s);
        total = memory.attempts;
    }
    const size_t step = total / 300 + 1;
    bool completed = false;
    for (size_t fail = 1; !completed; fail += fail <= 400 ? 1 : step)
    {
        test_allocator_state memory = {.fail_on_attempt = fail};
        litryn_editor_session *s = NULL;
        litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 46, &policy, main, strlen(main), files, 3, NULL, &s);
        litryn_live_report report = {0};
        r = r == LITRYN_OK ? litryn_editor_session_prepare(s, &report) : r;
        litryn_vector listing = {0};
        r = r == LITRYN_OK && report.status == LITRYN_OK
                ? litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision,
                                                      true, SIZE_MAX, &listing)
                : r;
        completed = r == LITRYN_OK && report.status == LITRYN_OK && memory.attempts < fail;
        litryn_vector_destroy(&listing);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
        CHECK(fail <= total + step);
    }
    puts("PASS project paths past 256 bytes compose cold and after an edit, are listed and located "
         "whole, and name a book; every allocation failure is clean");
    return true;
}

static litryn_live_report granted_report(litryn_editor_session *s)
{
    litryn_editor_command trust = {.sequence = 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    litryn_live_report report = {.status = LITRYN_ERROR_INVALID_ARGUMENT};
    if (litryn_editor_session_execute(s, &trust, &receipt) != LITRYN_OK ||
        !litryn_editor_session_authorized(s) ||
        litryn_editor_session_prepare(s, &report) != LITRYN_OK)
    {
        report.status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return report;
}

/* The bytes typing "Z" at a session's edit stop gives, or "" when there is no such stop. */
static bool typed_at(const char *main, const char *one, size_t at, char *out, size_t capacity)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(main, one, NULL, &memory, &s) == LITRYN_OK);
    litryn_live_report report = granted_report(s);
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    CHECK(report.status == LITRYN_OK && litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
          snap.interaction && litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    *out = 0;
    if (at < geometry.count * 2 &&
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, at, &stop) == LITRYN_OK)
    {
        const litryn_live_edit_target caret = {.epoch = snap.epoch,
                                               .generation = snap.generation,
                                               .revision = snap.revision,
                                               .attempt = snap.attempt,
                                               .publication = snap.publication,
                                               .evaluation = geometry.identity.evaluation,
                                               .resources = geometry.identity.resources,
                                               .target = stop.target,
                                               .anchor = at,
                                               .focus = at};
        litryn_editor_command c = {.sequence = 10,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                   .target = caret,
                                   .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                   .text = "Z",
                                   .length = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        CHECK(length < capacity);
        memcpy(out, bytes, length);
        out[length] = 0;
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* Typing in a main-file story that calls a chapter's Lua commands: every edit stop gives the
 * bytes the same text in one file gives (the command's output and its body have the stops they
 * have in one file), and the chapter's story has none in the book. */
static bool types_as_one_file(const char *main, const char *one, const char *inlined)
{
    const char *tail = strstr(main, "\\include");
    CHECK(tail && strlen(inlined) == (size_t)(tail - main) + strlen(one));
    char book[2048];
    char alone[2048];
    size_t stops = 0;
    for (size_t at = 0;; ++at)
    {
        CHECK(typed_at(main, one, at, book, sizeof(book)));
        CHECK(typed_at(inlined, NULL, at, alone, sizeof(alone)));
        if (!*book)
        {
            break;
        }
        ++stops;
        const size_t prefix = strlen(book) - strlen(tail);
        CHECK(!strcmp(book + prefix, tail) && strlen(alone) == prefix + strlen(one) &&
              !strncmp(book, alone, prefix) && !strcmp(alone + prefix, one));
    }
    /* The inlined text's next stops are in the chapter's story, written in the same file. */
    CHECK(stops > 0 && *alone);
    return true;
}

/* A trusted session's facts over a book against the same text written in one file. */
static bool book_equals_inlined(const char *main, const char *one, const char *inlined)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_editor_session *t = NULL;
    litryn_vector book = {0};
    litryn_vector alone = {0};
    CHECK(open_book(main, one, NULL, &memory, &s) == LITRYN_OK);
    CHECK(open_book(inlined, NULL, NULL, &memory, &t) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s) && !litryn_editor_session_authorized(t));
    CHECK(facts_of(s, &book) && facts_of(t, &alone));
    CHECK(book.length == alone.length && !memcmp(book.data, alone.data, book.length));
    litryn_vector_destroy(&book);
    litryn_vector_destroy(&alone);
    litryn_editor_session_destroy(s);
    litryn_editor_session_destroy(t);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A book lists its spot inks where it reads each first, through its files: a chapter's stand
 * between the main file's before and after its \\include, as in the same text in one file. */
static bool spot_inks_of_a_book(void)
{
#define SPOT(name) "(spot: \"" name "\", fallback: (c: 9%, m: 0%, y: 0%, k: 0%))"
    static const char *const text[] = {"\\paginate(opening){\\color(" SPOT("Moss") "){Opening.}}\n",
                                       "\\paginate(river){\\color(" SPOT("Rust") "){River.}}\n",
                                       "\\paginate(estuary){\\color(" SPOT("Gold") "){Estuary.}}\n",
                                       "\\paginate(after){\\color(" SPOT("Clay") "){After.}}\n",
                                       "\\paginate(last){\\color(" SPOT("Teal") "){Last.}}\n"};
#undef SPOT
    static const char *const names[] = {"Moss", "Rust", "Gold", "Clay", "Teal"};
    char main[512], one[512], inlined[1024];
    CHECK(snprintf(main, sizeof(main), "%s\\include(\"ch/one.litryn\")\n%s", text[0], text[4]) <
          (int)sizeof(main));
    CHECK(snprintf(one, sizeof(one), "%s\\include(\"ch/two.litryn\")\n%s", text[1], text[3]) <
          (int)sizeof(one));
    CHECK(snprintf(inlined, sizeof(inlined), "%s%s%s%s%s", text[0], text[1], text[2], text[3],
                   text[4]) < (int)sizeof(inlined));
    test_allocator_state memory = {0};
    litryn_editor_session *s[2] = {0};
    CHECK(open_book(main, one, text[2], &memory, &s[0]) == LITRYN_OK);
    CHECK(open_book(inlined, NULL, NULL, &memory, &s[1]) == LITRYN_OK);
    litryn_vector facts[2] = {0};
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(facts_of(s[k], &facts[k]));
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(s[k], litryn_editor_session_state(s[k]).revision,
                                               &graph) == LITRYN_OK &&
              graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        CHECK(view.spot_count == 5);
        for (size_t i = 0; i < 5; ++i)
        {
            CHECK(!strcmp(view.spots[i].name, names[i]));
        }
        litryn_publishing_report_destroy(&graph);
    }
    CHECK(facts[0].length == facts[1].length &&
          !memcmp(facts[0].data, facts[1].data, facts[0].length));
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_vector_destroy(&facts[k]);
        litryn_editor_session_destroy(s[k]);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* (13) and I3 (1): one grant covers the book. A chapter's Lua is seen in its bytes by the
 * authorization, as is the main file's from a chapter's session; granted, a \lua setup and Lua
 * commands in any file of the book evaluate as the same text in one file does, each read from its
 * own file, and their refusals stand in their own file. */
static bool one_grant_for_the_book(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    static const char lua_chapter[] = "\\command(stamp){ return doc.text('S') }\n"
                                      "\\paginate(river){River \\stamp.}\n";
    CHECK(open_book(main_file, lua_chapter, chapter_two, &memory, &s) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_editor_session_destroy(s);
    static const char helpers_chapter[] = "\\paginate(river){River.}\n\n\\lua{x = 1}\n";
    CHECK(open_book(main_file, helpers_chapter, chapter_two, &memory, &s) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_editor_session_destroy(s);
    /* A chapter's session within a book whose main file holds Lua needs the book's grant. */
    char lua_main[2048];
    CHECK(snprintf(lua_main, sizeof(lua_main), "\\command(stamp){ return doc.text('S') }\n%s",
                   main_file) < (int)sizeof(lua_main));
    CHECK(open_within(lua_main, chapter_one, &memory, &s) == LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_live_report report = granted_report(s);
    /* Granted, it composes (no Lua is reached here: nothing calls \\stamp). */
    CHECK(report.status == LITRYN_OK);
    litryn_editor_session_destroy(s);
    /* The main file's session: a chapter's helpers and the Lua command using them, called in
     * both files, give the facts of the same text in one file. */
    static const char lua_one[] =
        "\\lua{function loud(s) return s .. '!' end}\n"
        "\\command(shout){ return doc.text(loud('hi')) }\n"
        "\\command(wrap, takes: inline){ return doc.content({doc.text("
        "'<'), body, doc.text('>')}) }\n"
        "\\paginate(river){River \\shout() and \\wrap{the \\strong{weir}}."
        "}\n";
    static const char calls[] = "\\paginate(opening){Opening \\shout, \\wrap{a \\emph{word}}.}\n"
                                "\\include(\"ch/one.litryn\")\n";
    char inlined[1024];
    CHECK(snprintf(inlined, sizeof(inlined),
                   "\\paginate(opening){Opening \\shout, \\wrap{a "
                   "\\emph{word}}.}\n%s",
                   lua_one) < (int)sizeof(inlined));
    CHECK(book_equals_inlined(calls, lua_one, inlined));
    CHECK(types_as_one_file(calls, lua_one, inlined));
    {
        /* The trust prompt names the file holding Lua. */
        CHECK(open_book(calls, lua_one, NULL, &memory, &s) == LITRYN_OK);
        litryn_vector state = {0};
        CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                                  65536, &state) == LITRYN_OK);
        CHECK(strstr((const char *)state.data,
                     "\"trustRequired\":true,\"luaFiles\":[\"ch/one.litryn\"]"));
        litryn_vector_destroy(&state);
        litryn_editor_session_destroy(s);
    }
    {
        /* However deep the folder it stands in. */
#define FOLDERS "a-folder-of-the-book/another-folder-of-the-book/one-more-folder-of-the-book/"
#define DEEP FOLDERS FOLDERS FOLDERS FOLDERS FOLDERS FOLDERS FOLDERS FOLDERS FOLDERS "one.litryn"
        CHECK(open_book("\\include(\"" DEEP "\")\n", NULL, NULL, &memory, &s) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(s, DEEP, lua_one, strlen(lua_one)) == LITRYN_OK);
        litryn_vector state = {0};
        CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                                  65536, &state) == LITRYN_OK);
        CHECK(litryn_vector_append(&state, "", 1) == LITRYN_OK);
        CHECK(
            strstr((const char *)state.data, "\"trustRequired\":true,\"luaFiles\":[\"" DEEP "\"]"));
        litryn_vector_destroy(&state);
        litryn_editor_session_destroy(s);
#undef DEEP
#undef FOLDERS
    }
    /* The main file's helpers and command, called in the chapter, and a chapter's helpers called
     * from the main file. */
    static const char main_helpers[] = "\\lua{function word() return 'W' end}\n"
                                       "\\command(stamp){ return doc.text(word()) }\n"
                                       "\\paginate(opening){Opening \\stamp.}\n"
                                       "\\include(\"ch/one.litryn\")\n";
    static const char calling[] = "\\paginate(river){River \\stamp.}\n";
    CHECK(snprintf(inlined, sizeof(inlined), "%.*s%s",
                   (int)(strstr(main_helpers, "\\include") - main_helpers), main_helpers,
                   calling) < (int)sizeof(inlined));
    CHECK(book_equals_inlined(main_helpers, calling, inlined));
    static const char used_helpers[] = "\\lua{function word() return 'C' end}\n"
                                       "\\paginate(river){River.}\n";
    static const char using_main[] = "\\command(stamp){ return doc.text(word()) }\n"
                                     "\\paginate(opening){Opening \\stamp.}\n"
                                     "\\include(\"ch/one.litryn\")\n";
    CHECK(snprintf(inlined, sizeof(inlined), "%.*s%s",
                   (int)(strstr(using_main, "\\include") - using_main), using_main,
                   used_helpers) < (int)sizeof(inlined));
    CHECK(book_equals_inlined(using_main, used_helpers, inlined));
    {
        /* A chapter's helper changed (same length) and supplied again: the warm book evaluates
         * the new helper, its facts those of a cold session over the new bytes. */
        char changed[sizeof(lua_one)];
        memcpy(changed, lua_one, sizeof(lua_one));
        *strchr(changed, '!') = '?';
        litryn_editor_session *cold = NULL;
        litryn_vector warm_facts = {0};
        litryn_vector cold_facts = {0};
        litryn_vector before = {0};
        CHECK(open_book(calls, lua_one, NULL, &memory, &s) == LITRYN_OK);
        CHECK(facts_of(s, &before));
        CHECK(litryn_editor_session_trusted(s));
        CHECK(litryn_editor_session_library_supply(s, "ch/one.litryn", changed, strlen(changed)) ==
              LITRYN_OK);
        /* Trust is bound to the Lua bytes reached (LANGUAGE §9): a chapter's new Lua asks
         * again, and nothing runs until it is granted. */
        CHECK(!litryn_editor_session_trusted(s) && !litryn_editor_session_authorized(s));
        litryn_live_report refused;
        /* It renders with stand-ins (LANGUAGE §9); its facts stay refused. */
        CHECK(litryn_editor_session_prepare(s, &refused) == LITRYN_OK);
        CHECK(open_book(calls, changed, NULL, &memory, &cold) == LITRYN_OK);
        CHECK(facts_of(s, &warm_facts) && facts_of(cold, &cold_facts));
        CHECK(warm_facts.length == cold_facts.length &&
              !memcmp(warm_facts.data, cold_facts.data, cold_facts.length));
        /* The facts hold the evaluated text: the helper's change is seen. */
        CHECK(before.length != warm_facts.length ||
              memcmp(before.data, warm_facts.data, before.length));
        litryn_vector_destroy(&before);
        litryn_vector_destroy(&warm_facts);
        litryn_vector_destroy(&cold_facts);
        litryn_editor_session_destroy(s);
        litryn_editor_session_destroy(cold);
        /* The same from a chapter's session within its book, the main file's helper changed. */
        char main_changed[sizeof(main_helpers)];
        memcpy(main_changed, main_helpers, sizeof(main_helpers));
        *strchr(main_changed, 'W') = 'V';
        CHECK(open_within(main_helpers, calling, &memory, &s) == LITRYN_OK);
        CHECK(facts_of(s, &warm_facts));
        litryn_vector_destroy(&warm_facts);
        CHECK(litryn_editor_session_library_supply(s, "book.litryn", main_changed,
                                                   strlen(main_changed)) == LITRYN_OK);
        CHECK(open_within(main_changed, calling, &memory, &cold) == LITRYN_OK);
        CHECK(facts_of(s, &warm_facts) && facts_of(cold, &cold_facts));
        CHECK(warm_facts.length == cold_facts.length &&
              !memcmp(warm_facts.data, cold_facts.data, cold_facts.length));
        litryn_vector_destroy(&warm_facts);
        litryn_vector_destroy(&cold_facts);
        litryn_editor_session_destroy(s);
        litryn_editor_session_destroy(cold);
    }
    {
        /* From the chapter's session within its book: the main file's setup and command run under
         * the book's grant, as in the main file's session. */
        CHECK(open_within(main_helpers, calling, &memory, &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_authorized(s));
        report = granted_report(s);
        CHECK(report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(s);
    }
    {
        /* A chapter's helpers that do not compile are a problem of the chapter, with the runtime's
         * message, and so is its command failing at run time: the rest is set. */
        static const char broken[] = "\\lua{x = = 1}\n"
                                     "\\paginate(river){\\heading(weir, level: 1){Weir}\n\n"
                                     "River.}\n";
        static const char failing[] = "\\command(bad){ return nope() }\n"
                                      "\\paginate(river){\\heading(weir, level: 1){Weir}\n\n"
                                      "River \\bad.}\n";
        CHECK(open_book(main_file, broken, chapter_two, &memory, &s) == LITRYN_OK);
        report = granted_report(s);
        CHECK(one_problem_says(s, &report, 3444,
                               (size_t)(strstr(main_file, "\\include") - main_file), "near"));
        litryn_editor_session_destroy(s);
        CHECK(open_book(main_file, failing, chapter_two, &memory, &s) == LITRYN_OK);
        report = granted_report(s);
        CHECK(one_problem_says(s, &report, 3199,
                               (size_t)(strstr(main_file, "\\include") - main_file), "nope"));
        litryn_editor_session_destroy(s);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS one grant covers the book: Lua in any of its files needs it, evaluates as one "
         "file's, each read from its own file");
    return true;
}

static bool read_file(const char *relative, char *out, size_t capacity)
{
    char path[1024];
    CHECK(snprintf(path, sizeof(path), "%s/%s", LITRYN_TEST_ROOT, relative) < (int)sizeof(path));
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    const size_t n = fread(out, 1, capacity - 1, f);
    fclose(f);
    CHECK(n < capacity - 1);
    out[n] = 0;
    return true;
}

/* The bundled book: Document identity writes the author into its main file's \document. */
static bool bundled_book_identity(void)
{
    static char main[8192], one[8192], two[8192];
    CHECK(read_file("examples/book/book.litryn", main, sizeof(main)) &&
          read_file("examples/book/chapters/one.litryn", one, sizeof(one)) &&
          read_file("examples/book/chapters/two.litryn", two, sizeof(two)));
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 44, &policy, main,
                                                  strlen(main), NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "chapters/one.litryn", one, strlen(one)) ==
              LITRYN_OK &&
          litryn_editor_session_library_supply(s, "chapters/two.litryn", two, strlen(two)) ==
              LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_editor_command identity = {.sequence = 1,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                      .furniture_field = 1,
                                      .text = "Someone",
                                      .length = 7};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &identity, &receipt) == LITRYN_OK);
    if (receipt.status != LITRYN_OK)
    {
        fprintf(stderr, "identity status %d refusal %d\n", (int)receipt.status,
                (int)receipt.tree_refusal);
    }
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length < sizeof(main));
    memcpy(main, bytes, length);
    main[length] = 0;
    CHECK(strstr(main, "\\document(author: \"Someone\", size: a6"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A library in its own session (EDITOR_APP "Library sessions"): book_context naming the document
 * that \use's it composes that document with this session's bytes as the library; a Source edit
 * of the library composes as a cold session of the document with the edited library, Undo is the
 * library session's own and restores the first composition, and a file neither included nor
 * used still refuses as detached. */
/* Allocations a session holds more after 60 distinct edits of the three digits at `at` than
 * before them (after 10 to settle), each edit composed. */
static bool edit_growth(litryn_editor_session *s, test_allocator_state *memory, size_t at,
                        size_t *out)
{
    size_t held = 0;
    for (size_t i = 1; i <= 70; ++i)
    {
        char value[4];
        snprintf(value, sizeof(value), "%03zu", i);
        const litryn_editor_source_change d = {at, at + 3, value, 3};
        litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                   .changes = &d,
                                   .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.update.committed);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        if (i == 10)
        {
            held = memory->live_count;
        }
    }
    *out = memory->live_count - held;
    return true;
}

static bool library_session(void)
{
    static const char document[] = "\\use(house, file: \"styles/house.litryn\")\n"
                                   "\\paginate(text){\\block(house.body){Alpha beta gamma delta "
                                   "epsilon zeta eta theta iota kappa lambda mu.}}\n";
    static const char library[] = "\\style(body, font-size: 11pt, leading: 14pt)\n";
    static const char edited[] = "\\style(body, font-size: 16pt, leading: 14pt)\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();

    const struct
    {
        const char *library;
    } cases[] = {{library}, {edited}};

    /* Facts are the session's own storage: each cold session outlives its facts. */
    litryn_vector cold[2] = {{0}, {0}};
    litryn_editor_session *mains[2] = {NULL, NULL};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 44, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &mains[i]) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(mains[i], "styles/house.litryn",
                                                   cases[i].library,
                                                   strlen(cases[i].library)) == LITRYN_OK);
        CHECK(facts_of(mains[i], &cold[i]));
    }
    CHECK(cold[0].length != cold[1].length || memcmp(cold[0].data, cold[1].data, cold[0].length));
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 45, &policy,
                                                  library, strlen(library), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "report.litryn", document, strlen(document)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_book_context(s, "report.litryn", "styles/house.litryn") ==
          LITRYN_OK);
    litryn_vector warm = {0};
    CHECK(facts_of(s, &warm));
    CHECK(warm.length == cold[0].length && !memcmp(warm.data, cold[0].data, warm.length));
    litryn_vector_destroy(&warm);
    /* The library's own Source edit, one step of its own journal. */
    const size_t at = (size_t)(strstr(library, "11pt") - library);
    const litryn_editor_source_change change = {at, at + 2, "16", 2};
    litryn_editor_receipt receipt;
    litryn_editor_command source = {.sequence = litryn_editor_session_sequence(s) + 1,
                                    .revision = litryn_editor_session_state(s).revision,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
    CHECK(litryn_editor_session_execute(s, &source, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_history(s).steps == 1);
    CHECK(facts_of(s, &warm));
    CHECK(warm.length == cold[1].length && !memcmp(warm.data, cold[1].data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_editor_command undo = {.sequence = litryn_editor_session_sequence(s) + 1,
                                  .revision = litryn_editor_session_state(s).revision,
                                  .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(facts_of(s, &warm));
    CHECK(warm.length == cold[0].length && !memcmp(warm.data, cold[0].data, warm.length));
    litryn_vector_destroy(&warm);
    /* A refused library edit stands in the library's own Source, at its bytes, with the library
     * state's own problem; a syntax error is its Source's own. Each is undone to equal to cold. */
    {
        const char *bad[] = {"11qt", "11pt)\n\\style(x, "};
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_editor_source_change ch = {at, at + 4, bad[k], strlen(bad[k])};
            litryn_editor_command e = {.sequence = litryn_editor_session_sequence(s) + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                       .changes = &ch,
                                       .count = 1};
            CHECK(litryn_editor_session_execute(s, &e, &receipt) == LITRYN_OK &&
                  receipt.update.committed);
            litryn_live_report composed;
            CHECK(litryn_editor_session_prepare(s, &composed) == LITRYN_OK &&
                  composed.status == LITRYN_OK);
            litryn_editor_problem told[4];
            const size_t count = litryn_editor_session_problems_from(s, 0, told, 4);
            CHECK(count && told[0].from >= at && told[0].to <= strlen(library) + strlen(bad[k]) &&
                  (k || told[0].from == at));
            /* A value no graph reads is the library's first problem, what is written wrong one of
             * its own, and neither is told twice. */
            const unsigned refused = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                     (unsigned)LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED;
            for (size_t i = 0; i < count; ++i)
            {
                CHECK((told[i].code == refused) == (!k && !i));
            }
            if (!k)
            {
                litryn_vector own = {0};
                CHECK(litryn_editor_session_library_state(s,
                                                          litryn_editor_session_state(s).revision,
                                                          true, 65536, &own) == LITRYN_OK);
                CHECK(own.length && strstr((const char *)own.data, "\"ownProblem\":{\"line\":1,"));
                litryn_vector_destroy(&own);
            }
            litryn_editor_command u = {.sequence = litryn_editor_session_sequence(s) + 1,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &u, &receipt) == LITRYN_OK &&
                  receipt.update.committed);
            CHECK(facts_of(s, &warm));
            CHECK(warm.length == cold[0].length && !memcmp(warm.data, cold[0].data, warm.length));
            litryn_vector_destroy(&warm);
        }
    }
    /* The document's text is another file's: no edit target, and its paginate's composer is
     * refused as included, the library's bytes unchanged. */
    CHECK(story_starts(s) == 0);
    {
        litryn_editor_command c = {.sequence = litryn_editor_session_sequence(s) + 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_STORY_COMPOSITION};
        c.text = "text";
        c.length = 4;
        c.composition_field = LITRYN_COMPOSITION_COMPOSER;
        c.composition_amount = 1;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status != LITRYN_OK &&
              receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED && !receipt.update.committed);
        size_t length = 0;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        CHECK(length == strlen(library) && !memcmp(bytes, library, length));
    }
    /* Each allocation of the composition after the library's edit, which composes the document
     * with the library's new bytes and supplies them to the bank, may fail: the step stays
     * committed, nothing leaks, and the next composition is equal to cold. A fresh session
     * each time. */
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state swept = {0};
        litryn_editor_session *f = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&swept), 50, &policy,
                                                      library, strlen(library), NULL, 0, NULL,
                                                      &f) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(f, "report.litryn", document,
                                                   strlen(document)) == LITRYN_OK);
        CHECK(litryn_editor_session_book_context(f, "report.litryn", "styles/house.litryn") ==
              LITRYN_OK);
        CHECK(facts_of(f, &warm));
        litryn_vector_destroy(&warm);
        litryn_editor_command step = {.sequence = litryn_editor_session_sequence(f) + 1,
                                      .revision = litryn_editor_session_state(f).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        CHECK(litryn_editor_session_execute(f, &step, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        litryn_live_report failed;
        const size_t at_failure = swept.attempts + attempt;
        swept.fail_on_attempt = at_failure;
        const litryn_result r = litryn_editor_session_prepare(f, &failed);
        swept.fail_on_attempt = 0;
        const bool reached = swept.attempts >= at_failure;
        CHECK(r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(litryn_editor_session_history(f).steps == 1);
        CHECK(facts_of(f, &warm));
        CHECK(warm.length == cold[1].length && !memcmp(warm.data, cold[1].data, warm.length));
        litryn_vector_destroy(&warm);
        litryn_editor_session_destroy(f);
        CHECK(!swept.live_count && !swept.metadata_error);
        if (!reached)
        {
            CHECK(attempt > 2);
            break;
        }
    }
    /* Every keystroke is new library bytes: the bank and its parsed files stay bounded, the
     * library's session holding no more per edit than the document's own session editing its
     * text does (its history). */
    {
        static const char counted[] = "\\style(body, font-size: 11pt, leading: 14pt)\n"
                                      "\\style(extra, font-size: 9.000pt)\n";
        test_allocator_state grown = {0};
        litryn_editor_session *l = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&grown), 51, &policy,
                                                      counted, strlen(counted), NULL, 0, NULL,
                                                      &l) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(l, "report.litryn", document,
                                                   strlen(document)) == LITRYN_OK);
        CHECK(litryn_editor_session_book_context(l, "report.litryn", "styles/house.litryn") ==
              LITRYN_OK);
        size_t own = 0;
        CHECK(edit_growth(l, &grown, (size_t)(strstr(counted, "000") - counted), &own));
        litryn_editor_session_destroy(l);
        char text[sizeof(document) + 4];
        const size_t alpha = (size_t)(strstr(document, "Alpha") - document);
        CHECK(snprintf(text, sizeof(text), "%.*s000 %s", (int)alpha, document, document + alpha) ==
              (int)sizeof(document) + 3);
        test_allocator_state plain = {0};
        litryn_editor_session *d = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&plain), 52, &policy,
                                                      text, strlen(text), NULL, 0, NULL,
                                                      &d) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(d, "styles/house.litryn", library,
                                                   strlen(library)) == LITRYN_OK);
        size_t used = 0;
        CHECK(edit_growth(d, &plain, alpha, &used));
        litryn_editor_session_destroy(d);
        CHECK(own <= used);
        CHECK(!grown.live_count && !plain.live_count);
    }
    /* The library state lists the library at its path with the session's bytes. */
    litryn_vector state = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, true,
                                              65536, &state) == LITRYN_OK);
    CHECK(state.length && strstr((const char *)state.data, "\"path\":\"styles/house.litryn\""));
    litryn_vector_destroy(&state);
    litryn_editor_session_destroy(s);
    /* A file the document neither includes nor uses: detached, refused. */
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 46, &policy,
                                                  library, strlen(library), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "report.litryn", document, strlen(document)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_book_context(s, "report.litryn", "styles/other.litryn") ==
          LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status != LITRYN_OK &&
          report.publishing_hint == LITRYN_PUBLISHING_HINT_BOOK_DETACHED);
    litryn_editor_session_destroy(s);
    litryn_vector_destroy(&cold[0]);
    litryn_vector_destroy(&cold[1]);
    litryn_editor_session_destroy(mains[0]);
    litryn_editor_session_destroy(mains[1]);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library in its own session composes the document that uses it with its bytes, "
         "edits warm equal to cold with its own Undo, and a file the document does not use "
         "refuses as detached");
    return true;
}

/* Within a book of several files a library's own session composes what the book's does, the files
 * it includes among them, whether or not the library declares an artwork. */
static bool library_session_of_a_book(void)
{
    static const char book[] = "\\use(house, file: \"styles/house.litryn\")\n"
                               "\\include(\"ch/one.litryn\")\n"
                               "\\paginate(text){\\block(house.body){Alpha beta gamma.}}\n";
    static const char chapter[] = "\\paginate(one){\\block(house.body){Delta epsilon.}}\n";
    static const char *const libraries[] = {
        "\\style(body, font-size: 11pt, leading: 14pt)\n",
        "\\style(body, font-size: 11pt, leading: 14pt)\n"
        "\\artwork(bar){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.1in, fill: black)}\n"};
    const litryn_live_policy policy = session_policy();
    for (size_t i = 0; i < sizeof(libraries) / sizeof(*libraries); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *sessions[2] = {NULL, NULL};
        litryn_vector facts[2] = {{0}, {0}};
        for (size_t k = 0; k < 2; ++k)
        {
            const char *const own = k ? libraries[i] : book;
            const char *const other = k ? book : libraries[i];
            litryn_editor_session **s = &sessions[k];
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 53 + k,
                                                          &policy, own, strlen(own), NULL, 0, NULL,
                                                          s) == LITRYN_OK);
            CHECK(litryn_editor_session_library_supply(*s, "ch/one.litryn", chapter,
                                                       strlen(chapter)) == LITRYN_OK);
            CHECK(litryn_editor_session_library_supply(*s,
                                                       k ? "report.litryn" : "styles/house.litryn",
                                                       other, strlen(other)) == LITRYN_OK);
            CHECK(!k || litryn_editor_session_book_context(*s, "report.litryn",
                                                           "styles/house.litryn") == LITRYN_OK);
            CHECK(facts_of(*s, &facts[k]));
        }
        CHECK(facts[0].length && facts[0].length == facts[1].length &&
              !memcmp(facts[0].data, facts[1].data, facts[0].length));
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_vector_destroy(&facts[k]);
            litryn_editor_session_destroy(sessions[k]);
        }
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A library holding Lua, in its own session: the document's call runs the library's command as
 * a cold session of the document with the same library bytes does; an edit of its Lua lapses
 * the grant, and one new grant holds across the next compositions. */
static bool library_session_lua(void)
{
    static const char document[] = "\\use(house, file: \"styles/house.litryn\")\n"
                                   "\\paginate(text){Stamped \\house.stamp.}\n";
    static const char library[] = "\\command(stamp){ return doc.text('S') }\n";
    static const char edited[] = "\\command(stamp){ return doc.text('T') }\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    const char *bytes[] = {library, edited};
    litryn_vector cold[2] = {{0}, {0}};
    litryn_editor_session *mains[2] = {NULL, NULL};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 47, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &mains[i]) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(mains[i], "styles/house.litryn", bytes[i],
                                                   strlen(bytes[i])) == LITRYN_OK);
        CHECK(facts_of(mains[i], &cold[i]));
    }
    CHECK(cold[0].length != cold[1].length || memcmp(cold[0].data, cold[1].data, cold[0].length));
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 48, &policy,
                                                  library, strlen(library), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "report.litryn", document, strlen(document)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_book_context(s, "report.litryn", "styles/house.litryn") ==
          LITRYN_OK);
    CHECK(!litryn_editor_session_authorized(s));
    litryn_vector warm = {0};
    CHECK(facts_of(s, &warm));
    CHECK(warm.length == cold[0].length && !memcmp(warm.data, cold[0].data, warm.length));
    litryn_vector_destroy(&warm);
    const size_t at = (size_t)(strchr(library, 'S') - library);
    const litryn_editor_source_change change = {at, at + 1, "T", 1};
    litryn_editor_receipt receipt;
    litryn_editor_command source = {.sequence = litryn_editor_session_sequence(s) + 1,
                                    .revision = litryn_editor_session_state(s).revision,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
    CHECK(litryn_editor_session_execute(s, &source, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(!litryn_editor_session_authorized(s));
    CHECK(facts_of(s, &warm)); /* One new grant. */
    CHECK(warm.length == cold[1].length && !memcmp(warm.data, cold[1].data, warm.length));
    litryn_vector_destroy(&warm);
    litryn_live_report again;
    CHECK(litryn_editor_session_prepare(s, &again) == LITRYN_OK && again.status == LITRYN_OK);
    CHECK(litryn_editor_session_authorized(s));
    litryn_editor_session_destroy(s);
    litryn_vector_destroy(&cold[0]);
    litryn_vector_destroy(&cold[1]);
    litryn_editor_session_destroy(mains[0]);
    litryn_editor_session_destroy(mains[1]);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's Lua in its own session runs as a cold session of the document does; "
         "a Lua edit lapses the grant and one new grant holds");
    return true;
}

/* A library's heading has a qualified id. The entry may be referred to, but
 * its origin is a call here and can never take another id on its behalf. */
static bool library_reference(void)
{
    static const char document[] = "\\use(house, file: \"house.litryn\")\n"
                                   "\\paginate(text){\\house.part\n\nSee.}\n";
    static const char library[] = "\\command(part, returns: blocks){ return doc.heading({level=1,"
                                  "id='made',body=doc.text('Made')}) }\n";
    static const char expected[] =
        "\\use(house, file: \"house.litryn\")\n"
        "\\paginate(text){\\house.part\n\nSee\\ref(house.made, show: title).}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 47, &policy,
                                                  document, strlen(document), NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "house.litryn", library, strlen(library)) ==
          LITRYN_OK);
    litryn_vector first = {0};
    CHECK(facts_of(s, &first));
    litryn_vector_destroy(&first);
    const size_t at = (size_t)(strrchr(document, '.') - document);
    const size_t call = (size_t)(strstr(document, "\\house.part") - document);
    litryn_editor_command c = {.sequence = 100,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = LITRYN_EDITOR_REFERENCE,
                               .from = at,
                               .to = at,
                               .reference = {.from = call,
                                             .to = call + strlen("\\house.part"),
                                             .show = LITRYN_LIVE_REFERENCE_TITLE},
                               .text = "other",
                               .length = strlen("other")};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK && !receipt.update.committed &&
          receipt.edit_refusal == LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET);
    ++c.sequence;
    c.reference.from = c.reference.to = 0;
    c.text = "house.made";
    c.length = strlen("house.made");
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    char own[256];
    char held[256];
    CHECK(both_files(s, false, own, held, sizeof(own)) && !strcmp(own, expected) &&
          !strcmp(held, library));
    CHECK(facts_of(s, &first));
    litryn_vector_destroy(&first);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a reference uses a library's qualified id, leaving the command and its call intact");
    return true;
}

/* A library holding artworks, in its own session: each edit of the library composes the document
 * using its artwork as a cold session of the document with the same library bytes does, the
 * artwork read from the library's bytes as they stand, never one edit behind; Undo restores it.
 * With plans kept and verified too. */
static bool library_session_artworks(void)
{
    static const char document[] =
        "\\use(house, file: \"styles/house.litryn\")\n"
        "\\let(edition: \"the document's\")\n"
        "\\page(p, width: 5in, height: 3in){\\house.mark(x: 0.5in, y: 0.5in){Body text.}}\n";
    static const char library[] =
        "\\let(rust: (r: 160, g: 70, b: 40), edition: \"Autumn\")\n"
        "\\artwork(mark){\\rectangle(width: 3in, height: 1in, fill: rust)\n"
        "  \\frame(x: 0.1in, y: 0.1in, width: 2.5in, height: 0.6in){\\edition: \\body}}\n";
    static const char edited[] =
        "\\let(rust: (r: 160, g: 70, b: 40), edition: \"Winter\")\n"
        "\\artwork(mark){\\rectangle(width: 3in, height: 1in, fill: rust)\n"
        "  \\frame(x: 0.1in, y: 0.1in, width: 2.5in, height: 0.6in){\\edition: \\body}}\n";
    test_allocator_state memory = {0};
    for (int reuse = 0; reuse < 2; ++reuse)
    {
        litryn_live_native_policy native = session_native;
        native.reuse_plans = native.verify_pages = reuse != 0;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        const char *bytes[] = {library, edited};
        litryn_vector cold[2] = {{0}, {0}};
        litryn_editor_session *mains[2] = {NULL, NULL};
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 47, &policy,
                                                          document, strlen(document), NULL, 0, NULL,
                                                          &mains[i]) == LITRYN_OK);
            CHECK(litryn_editor_session_library_supply(mains[i], "styles/house.litryn", bytes[i],
                                                       strlen(bytes[i])) == LITRYN_OK);
            CHECK(facts_of(mains[i], &cold[i]));
        }
        CHECK(cold[0].length != cold[1].length ||
              memcmp(cold[0].data, cold[1].data, cold[0].length));
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 48, &policy,
                                                      library, strlen(library), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(s, "report.litryn", document,
                                                   strlen(document)) == LITRYN_OK);
        CHECK(litryn_editor_session_book_context(s, "report.litryn", "styles/house.litryn") ==
              LITRYN_OK);
        litryn_vector warm = {0};
        CHECK(facts_of(s, &warm));
        CHECK(warm.length == cold[0].length && !memcmp(warm.data, cold[0].data, warm.length));
        litryn_vector_destroy(&warm);
        const size_t at = (size_t)(strstr(library, "Autumn") - library);
        const litryn_editor_source_change change = {at, at + 6, "Winter", 6};
        litryn_editor_receipt receipt;
        litryn_editor_command source = {.sequence = litryn_editor_session_sequence(s) + 1,
                                        .revision = litryn_editor_session_state(s).revision,
                                        .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                        .changes = &change,
                                        .count = 1};
        CHECK(litryn_editor_session_execute(s, &source, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(facts_of(s, &warm));
        CHECK(warm.length == cold[1].length && !memcmp(warm.data, cold[1].data, warm.length));
        litryn_vector_destroy(&warm);
        litryn_editor_command undo = {.sequence = litryn_editor_session_sequence(s) + 1,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        CHECK(facts_of(s, &warm));
        CHECK(warm.length == cold[0].length && !memcmp(warm.data, cold[0].data, warm.length));
        litryn_vector_destroy(&warm);
        litryn_editor_session_destroy(s);
        litryn_vector_destroy(&cold[0]);
        litryn_vector_destroy(&cold[1]);
        litryn_editor_session_destroy(mains[0]);
        litryn_editor_session_destroy(mains[1]);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS a library's artwork in its own session composes the document as cold does at "
         "each edit and its Undo");
    return true;
}

int main(void)
{
    static test_allocator_state fonts;
    CHECK(session_fonts(&fonts));
    session_keeps();
    return chapter_uses_artwork() && written_page_follows_its_line() && composes_as_one_file() &&
                   refusals_are_located() && wrong_includes_cost_themselves() &&
                   broken_files_are_included() && included_document_left_out() &&
                   book_state_holds() && long_chapter_composes() && main_file_edits_in_book() &&
                   a_value_reaches_the_chapters() && nested_includes() &&
                   refusal_among_problems() && within_its_book() && audited_kinds_both_ways() &&
                   label_rename_across_files() && frame_delete_across_files() &&
                   spot_inks_of_a_book() && one_grant_for_the_book() && bundled_book_identity() &&
                   library_session() && library_session_of_a_book() && library_session_lua() &&
                   library_reference() && library_session_artworks() && long_paths_compose_whole()
               ? 0
               : 1;
}
