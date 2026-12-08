/* Books (LANGUAGE_12 §7, Includes): \include splices a project file's producers, stories and
 * declarations into one graph while each file keeps its own Source. The book and the same
 * text written in one file compose alike; a problem in an included file is located at its
 * \include with that file's own line and column; the main session edits only by Source. */
#include "editor_session.h"
#include "library.h"
#include "test.h"
#include "test_live_native.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    litryn_result r = litryn_editor_session_create(test_allocator_make(memory), 42, &policy, source,
                                                   strlen(source), out);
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
            *included |= 1u << view.stories[i].whole.source_entry;
        }
    }
    litryn_publishing_destroy(graph.result);
    return pages;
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
                                              65536, &state) == LITRYN_OK);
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

/* A refusal of the book, located at the \include in the main file. */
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
    CHECK(report.status != LITRYN_OK && report.native_has_origin);
    const char *at = strstr(source, "\\include(\"ch/one");
    CHECK(at && report.native_origin_start == (size_t)(at - source) &&
          report.native_origin_length == strlen("\\include(\"ch/one.litryn\")"));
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
    /* Every problem the wire lists stands in the main file's bytes. */
    litryn_editor_problem problems[16];
    const size_t count = litryn_editor_session_problems(s, &report, problems, 16);
    CHECK(count >= 1);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(problems[i].from <= problems[i].to && problems[i].to <= strlen(source));
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool refused_at(const char *source, size_t start, litryn_publishing_hint hint)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(source, chapter_one, chapter_two, &memory, &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.status != LITRYN_OK && report.native_has_origin &&
          report.native_origin_start == start && report.publishing_hint == hint);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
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
    /* A setup that does not compile, at its \\lua; a command failing at run time, at the call. */
    CHECK(located(main_file, "\\paginate(river){A}\n\n\\lua{x = = 1}\n", "ch/one.litryn", 3, 1));
    CHECK(located(main_file, "\\paginate(river){A \\bad.}\n\\command(bad){ return nope() }\n",
                  "ch/one.litryn", 1, 20));
    /* Root text has no owner in an included file either. */
    CHECK(located(main_file, "\\paginate(river){A}\n\nLoose text\n", "ch/one.litryn", 3, 1));
    /* Its own syntax problem. */
    CHECK(located(main_file, "\\paginate(river){\\heading(level: 1{A}\n", NULL, 0, 0));
    /* Included twice: at the second; a malformed \include: at itself. */
    CHECK(refused_at("\\include(\"ch/one.litryn\")\n\\include(\"ch/one.litryn\")\n", 26,
                     LITRYN_PUBLISHING_HINT_INCLUDE_REPEATED));
    CHECK(
        refused_at("\\include(file: \"ch/one.litryn\")\n", 0, LITRYN_PUBLISHING_HINT_INCLUDE_FORM));
    CHECK(refused_at("\\include(\"ch/one.litryn\"){x}\n", 0, LITRYN_PUBLISHING_HINT_INCLUDE_FORM));
    {
        /* An empty {} after it means nothing (LANGUAGE_12 §12). */
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        char ended[2048];
        const char *at = strstr(main_file, "\\include(\"ch/one.litryn\")") +
                         strlen("\\include(\"ch/one.litryn\")");
        CHECK(snprintf(ended, sizeof(ended), "%.*s{}%s", (int)(at - main_file), main_file, at) <
              (int)sizeof(ended));
        CHECK(open_book(ended, chapter_one, chapter_two, &memory, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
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

/* The guard and the listing hold before any prepare; a chapter replaced by bytes of the same
 * length composes as a cold session over those bytes; a refusal inside a chapter is listed with
 * its line and column; a chapter's \use of a Lua library needs the grant. */
static bool book_state_holds(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    CHECK(open_book(main_file, chapter_one, chapter_two, &memory, &s) == LITRYN_OK);
    /* A kind no audit admits yet refuses in a book, before any prepare. */
    litryn_editor_command order = {.sequence = 1,
                                   .revision = litryn_editor_session_state(s).revision,
                                   .kind = LITRYN_EDITOR_PAGE_ORDER};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &order, &receipt) == LITRYN_OK);
    CHECK(receipt.tree_refusal == LITRYN_PUBLISHING_TREE_INCLUDED && !receipt.update.committed);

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

    /* A duplicate id inside a chapter: listed at its own line and column there. */
    const char duplicate[] = "\\paginate(river){A}\n\\paginate(opening){B}\n";
    CHECK(litryn_editor_session_library_supply(s, "ch/one.litryn", duplicate, strlen(duplicate)) ==
          LITRYN_OK);
    litryn_vector state = {0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, 65536,
                                              &state) == LITRYN_OK);
    CHECK(strstr((const char *)state.data, "{\"path\":\"ch/one.litryn\",\"status\":\"refused\","
                                           "\"problem\":{\"line\":2,\"column\":10,") != NULL);
    litryn_vector_destroy(&state);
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
    for (size_t i = 0; i < view.source_story_count && used < capacity; ++i)
    {
        const int n = snprintf(out + used, capacity - used, "%s%s@%u", i ? " " : "",
                               view.stories[i].id, (unsigned)view.stories[i].whole.source_entry);
        used += n > 0 ? (size_t)n : 0;
    }
    litryn_publishing_destroy(graph.result);
    return used < capacity;
}

/* A book refused at prepare, with the hint, where it stands in the main file, and the file and
 * line holding the refusal. */
static bool book_refused(litryn_editor_session *s, litryn_publishing_hint hint, size_t start,
                         const char *file, size_t line)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    if (report.status == LITRYN_OK || report.publishing_hint != hint ||
        report.native_origin_start != start || strcmp(report.included, file) ||
        report.included_line != line)
    {
        fprintf(stderr, "refused %d hint %d at %zu in '%s':%zu\n", (int)report.status,
                (int)report.publishing_hint, report.native_origin_start, report.included,
                report.included_line);
    }
    CHECK(report.status != LITRYN_OK && report.publishing_hint == hint &&
          report.native_origin_start == start && !strcmp(report.included, file) &&
          report.included_line == line);
    return true;
}

/* (12): an included file includes in turn, depth first in reading order; a cycle refuses with
 * its chain, a file twice anywhere in the book at the second, past the bounds at the bound;
 * a refusal in a nested file stands at the main file's \include leading there. */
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
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, 65536,
                                              &state) == LITRYN_OK);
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
    CHECK(book_refused(s, LITRYN_PUBLISHING_HINT_INCLUDE_CYCLE, at, "ch/two.litryn", 2));
    state = (litryn_vector){0};
    CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, 65536,
                                              &state) == LITRYN_OK);
    CHECK(strstr((const char *)state.data,
                 "\"chain\":\"the main file > ch/one.litryn > ch/two.litryn > ch/one.litryn\""));
    litryn_vector_destroy(&state);
    /* A nested file's own refusal (a duplicate id) stands at the main file's \include. */
    static const char clash[] = "\\paginate(river){Again.}\n";
    CHECK(litryn_editor_session_library_supply(s, "ch/two.litryn", clash, strlen(clash)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status != LITRYN_OK &&
          report.native_origin_start == at && !strcmp(report.included, "ch/two.litryn") &&
          report.included_line == 1);
    litryn_editor_session_destroy(s);
    /* Twice in the book: the main file includes two after one did. */
    static const char both[] = "\\paginate(opening){Opening.}\n\\include(\"ch/"
                               "one.litryn\")\n\\include(\"ch/two.litryn\")\n";
    CHECK(open_book(both, one, two, &memory, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status != LITRYN_OK &&
          report.publishing_hint == LITRYN_PUBLISHING_HINT_INCLUDE_REPEATED &&
          report.native_origin_start == (size_t)(strstr(both, "\\include(\"ch/two") - both));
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
    CHECK(book_refused(s, LITRYN_PUBLISHING_HINT_INCLUDE_LIMIT, at, "ch/d15.litryn", 2));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts("PASS nested includes compose in reading order; a cycle, a file twice and the depth "
         "bound refuse located");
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
        {LITRYN_EDITOR_STORY_COMPOSER, "opening", "river"},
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
                memcpy(c.style.bytes, target, strlen(target) + 1);
                c.property = (litryn_publishing_property_change){
                    .field = LITRYN_PRESENTATION_SIZE,
                    .size = {.absolute = {1, 6, false}, .em = {0, 1, false}}};
            }
            else
            {
                c.text = target;
                c.length = strlen(target);
                c.composition_value = 1;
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

/* A chapter's session within its book: the chapter's bytes as its Source, the main file and the
 * other chapter from the project. */
static litryn_result open_within(const char *main, const char *own, test_allocator_state *memory,
                                 litryn_editor_session **out)
{
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create(test_allocator_make(memory), 43, &policy, own,
                                                   strlen(own), out);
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

static litryn_result kinds_session(bool within, test_allocator_state *memory,
                                   litryn_editor_session **out)
{
    if (!within)
    {
        return open_book(kinds_main, kinds_chapter, NULL, memory, out);
    }
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create(test_allocator_make(memory), 44, &policy,
                                                   kinds_chapter, strlen(kinds_chapter), out);
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_library_supply(*out, "book.litryn", kinds_main,
                                                 strlen(kinds_main));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_book_context(*out, "book.litryn", "ch/one.litryn");
    }
    return r;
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
    CHECK(litryn_editor_session_create(test_allocator_make(memory), within ? 44 : 42, &policy, own,
                                       strlen(own), &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(cold, within ? "book.litryn" : "ch/one.litryn",
                                               other, strlen(other)) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        char path[32];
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
            snprintf(out, LITRYN_PUBLISHING_ID_BYTES, "#%zu", i);
        }
    }
    litryn_publishing_destroy(graph.result);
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
    litryn_publishing_destroy(graph.result);
    CHECK(found);
    return true;
}

/* The graphic `#N` as the graph holds it, its x one inch further right: an update request. */
static bool current_graphic(litryn_editor_session *s, const char *id,
                            litryn_publishing_graphic *out)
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
    litryn_publishing_destroy(graph.result);
    CHECK(found);
    snprintf(out->id, sizeof(out->id), "%s", id);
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
        snprintf(c->style.bytes, sizeof(c->style.bytes), "%s", name);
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
            c->composition_field = LITRYN_COMPOSITION_OBJECTIVE;
            c->composition_amount = 2;
            break;
        case LITRYN_EDITOR_COMPOSITION_PRESET:
            c->composition_value = 3;
            break;
        case LITRYN_EDITOR_SET_LANGUAGE:
            c->text = "da";
            c->length = 2;
            break;
        case LITRYN_EDITOR_NON_PRINTING:
            c->composition_value = 2u;
            break;
        case LITRYN_EDITOR_STORY_STYLE:
            snprintf(c->style.bytes, sizeof(c->style.bytes), "lead");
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
            c->furniture_field = 10;
            c->text = "bounds";
            c->length = 6;
            break;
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
            static const litryn_publishing_object_id main_order[] = {{"t2"}, {"t1"}};
            static const litryn_publishing_object_id chapter_order[] = {{"c2"}, {"c1"}};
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
            c->furniture_field = LITRYN_SEMANTIC_FIGURE_ANCHOR;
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
            static const litryn_publishing_object_id both[] = {{"head"}, {"side"}};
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
        case LITRYN_EDITOR_FRAME_AUTO:
        {
            /* A frame on the file's page: threaded after its story's last frame, or (automatic)
             * with a story of its own. */
            static litryn_publishing_frame_create f;
            const bool automatic = row->kind == LITRYN_EDITOR_FRAME_AUTO;
            f = (litryn_publishing_frame_create){.columns = 1};
            snprintf(f.page.bytes, sizeof(f.page.bytes), "%s", chapter ? "plate" : "cover");
            if (!automatic)
            {
                snprintf(f.id.bytes, sizeof(f.id.bytes), "%s", chapter ? "c3" : "t3");
                snprintf(f.story.bytes, sizeof(f.story.bytes), "%s", chapter ? "saga" : "tale");
                snprintf(f.after.bytes, sizeof(f.after.bytes), "%s", chapter ? "c1" : "t1");
            }
            const litryn_u64 at[] = {10, 130, 30, 8, 0, 0};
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
            snprintf(c->style.bytes, sizeof(c->style.bytes), "%s",
                     row->main_target ? row->main_target : "lead");
            break;
        default:
            break;
    }
}

static bool kinds_both_ways(bool within)
{
    /* Two books' sessions at once (warm and cold) hold more blocks than the default table. */
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
    litryn_editor_session *s = NULL;
    CHECK(kinds_session(within, &memory, &s) == LITRYN_OK);
    {
        litryn_vector first = {0}; /* Grants trust, as facts_of does. */
        CHECK(facts_of(s, &first));
        litryn_vector_destroy(&first);
    }
    static const kind_row rows[] = {
        {LITRYN_EDITOR_PARAGRAPH_STYLE, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_PARAGRAPH_COMPOSITION, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_SET_FORMAT, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_TEXT_STYLE, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_COMPOSITION_PRESET, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_SET_COMPOSITION, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_SET_LANGUAGE, NULL, NULL, false, NULL},
        {LITRYN_EDITOR_STYLE_PARAGRAPH, "lead", "aside", true, NULL},
        {LITRYN_EDITOR_STYLE_COMPOSITION, "lead", "aside", false, NULL},
        {LITRYN_EDITOR_STYLE_PRESET, "lead", "aside", false, "made"},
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
        {LITRYN_EDITOR_FRAME_CREATE, "", "", false, NULL},
        {LITRYN_EDITOR_FRAME_AUTO, "", "", false, NULL},
        {LITRYN_EDITOR_VALUE_FIX, "", "", false, NULL},
    };
    litryn_u64 sequence = 100;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        const kind_row *row = rows + i;
        const bool visual = row->kind == LITRYN_EDITOR_SET_FORMAT ||
                            row->kind == LITRYN_EDITOR_TEXT_STYLE ||
                            row->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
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
            char graphic[LITRYN_PUBLISHING_ID_BYTES];
            CHECK(graphic_node(s, !other, graphic));
            litryn_editor_command c = {.sequence = sequence++,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = row->kind};
            kind_command(row, chapter, target, graphic, &c);
            litryn_publishing_graphic moved;
            if (row->kind == LITRYN_EDITOR_GRAPHIC)
            {
                CHECK(current_graphic(s, graphic, &moved));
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
                                   .composition_value = 2u};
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
        CHECK(snprintf(where, sizeof(where), "%s/tests/fonts/tinos/Tinos-%s.ttf", LITRYN_TEST_ROOT,
                       faces[i]) < (int)sizeof(where));
        FILE *f = fopen(where, "rb");
        CHECK(f != NULL);
        lengths[i] = fread(bytes[i], 1, sizeof(bytes[i]), f);
        fclose(f);
        CHECK(lengths[i] > 0 && lengths[i] < sizeof(bytes[i]));
        fonts[i] = bytes[i];
    }
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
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
        for (unsigned face = 0; face < 4; ++face)
        {
            char path[32];
            snprintf(path, sizeof(path), "fonts/tinos-%u.ttf", face);
            CHECK(litryn_editor_session_library_supply(s, path, fonts[face], lengths[face]) ==
                  LITRYN_OK);
            litryn_editor_command c = {.sequence = 100 + face,
                                       .revision = litryn_editor_session_state(s).revision,
                                       .kind = LITRYN_EDITOR_FONT_ADD,
                                       .style = {"Tinos"},
                                       .furniture_field = face,
                                       .text = path,
                                       .length = strlen(path)};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        }
        char own_after[8192];
        char held_after[8192];
        CHECK(both_files(s, within, own_after, held_after, sizeof(own_after)));
        CHECK(strstr(own_after, "\\font(\"Tinos\", file: \"fonts/tinos-0.ttf\")") &&
              strstr(own_after,
                     "\\font(\"Tinos\", file: \"fonts/tinos-3.ttf\", weight: 700, italic: true)") &&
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
        const size_t flow = v.pages[i].sequence;
        if (flow < v.sequence_count && (v.sequences[flow].whole.source_entry == 0) == own)
        {
            snprintf(out, LITRYN_PUBLISHING_ID_BYTES, "%s", v.pages[i].id);
        }
    }
    litryn_publishing_destroy(graph.result);
    CHECK(*out);
    return true;
}

/* A frame with its own story and a new rectangle, created on each file's declared page and on a
 * page its paginate generates. Another file's page refuses `included` with both files unchanged;
 * a generated page holds no object of its own (LANGUAGE_12 §4), so the session's own refuses as
 * in one file, unchanged and not as included; the session's own declared page commits warm
 * equal to cold. */
static bool new_objects_both_ways(void)
{
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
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
                char page[LITRYN_PUBLISHING_ID_BYTES];
                if (generated)
                {
                    CHECK(generated_page(s, !other, page));
                }
                else
                {
                    snprintf(page, sizeof(page), "%s", chapter ? "plate" : "cover");
                }
                litryn_publishing_frame_create f = {.columns = 1};
                snprintf(f.page.bytes, sizeof(f.page.bytes), "%s", page);
                for (size_t i = 0; i < 4; ++i)
                {
                    f.lengths[i] = inch;
                }
                f.lengths[4] = f.lengths[5] =
                    (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
                litryn_publishing_graphic g = {.kind = LITRYN_PUBLISHING_RECTANGLE,
                                               .rgb = {9, 9, 9},
                                               .lengths = {inch, inch, inch, inch, inch}};
                snprintf(g.page_id, sizeof(g.page_id), "%s", page);
                litryn_editor_command c = {.sequence = sequence++,
                                           .revision = litryn_editor_session_state(s).revision,
                                           .kind = automatic ? LITRYN_EDITOR_FRAME_AUTO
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
                if (other || generated)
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
    static test_allocation tracking[16384];
    memset(tracking, 0, sizeof(tracking));
    test_allocator_state memory = {.tracking = tracking, .tracking_capacity = 16384};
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

static bool audited_kinds_both_ways(void)
{
    CHECK(kinds_both_ways(false) && kinds_both_ways(true) && non_printing_both_ways() &&
          font_added_in_own_file() && new_objects_both_ways() && new_pages_both_ways() &&
          new_page_copies_own_decorations());
    puts("PASS every audited kind both ways in a book: the session's own record commits warm "
         "equal to cold, the other file's refuses included with every file unchanged");
    return true;
}

/* The book-level transaction (STATUS G7g): a label of the session's own file renamed with every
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
    memcpy(c.style.bytes, from, strlen(from) + 1);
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
    CHECK(litryn_editor_session_create(test_allocator_make(memory), 43, &policy, rename_chapter,
                                       strlen(rename_chapter), out) == LITRYN_OK);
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
    CHECK(litryn_editor_session_create(test_allocator_make(memory), within ? 43 : 42, &policy,
                                       now.own, strlen(now.own), &cold) == LITRYN_OK);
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

static bool label_rename_across_files(void)
{
    CHECK(rename_both_ways(false) && rename_both_ways(true));
    puts("PASS a label renamed in a book: its references in every file follow in one commit and "
         "one Undo step, warm equal to cold, unobservable on failure, refused once a file changed");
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
                                   .kind = LITRYN_EDITOR_STORY_COMPOSER,
                                   .text = id,
                                   .length = strlen(id),
                                   .composition_value = 1};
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
    /* A problem in the main file: at this file's start, naming the main file and its line. */
    char clash[2048];
    CHECK(snprintf(clash, sizeof(clash), "%s\\paginate(river){Again.}\n", main_file) <
          (int)sizeof(clash));
    CHECK(litryn_editor_session_library_supply(s, "book.litryn", clash, strlen(clash)) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status != LITRYN_OK &&
          report.native_origin_start == 0 && !strcmp(report.included, "book.litryn") &&
          report.included_line == 12);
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
        "\\paginate(river){River \\shout{} and \\wrap{the \\strong{weir}}."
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
        CHECK(litryn_editor_session_library_state(s, litryn_editor_session_state(s).revision, 65536,
                                                  &state) == LITRYN_OK);
        CHECK(strstr((const char *)state.data,
                     "\"trustRequired\":true,\"luaFiles\":[\"ch/one.litryn\"]"));
        litryn_vector_destroy(&state);
        litryn_editor_session_destroy(s);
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
        /* Trust is bound to the Lua bytes reached (LANGUAGE_12 §9a): a chapter's new Lua asks
         * again, and nothing runs until it is granted. */
        CHECK(!litryn_editor_session_trusted(s) && !litryn_editor_session_authorized(s));
        litryn_live_report refused;
        /* It renders with stand-ins (LANGUAGE_12 §9a); its facts stay refused. */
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
        /* A chapter's setup that does not compile, and its command failing at run time, refuse
         * the book as they refuse one file: no publication, the runtime's message on the wire. */
        static const char broken[] = "\\lua{x = = 1}\n\\paginate(river){River.}\n";
        static const char failing[] = "\\command(bad){ return nope() }\n"
                                      "\\paginate(river){River \\bad.}\n";
        CHECK(open_book(main_file, broken, chapter_two, &memory, &s) == LITRYN_OK);
        report = granted_report(s);
        CHECK(report.status != LITRYN_OK && report.document.outcome == LITRYN_DOCUMENT_SETUP &&
              report.document.runtime.diagnostic_length);
        litryn_editor_session_destroy(s);
        CHECK(open_book(main_file, failing, chapter_two, &memory, &s) == LITRYN_OK);
        report = granted_report(s);
        CHECK(report.status != LITRYN_OK && report.document.outcome == LITRYN_DOCUMENT_CALL &&
              strstr((const char *)report.document.diagnostic, "nope"));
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 44, &policy, main,
                                       strlen(main), &s) == LITRYN_OK);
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
    CHECK(strstr(main, "\\document(author:\"Someone\",size: a6"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    CHECK(session_fonts(&fonts));
    return composes_as_one_file() && refusals_are_located() && book_state_holds() &&
                   long_chapter_composes() && main_file_edits_in_book() && nested_includes() &&
                   within_its_book() && audited_kinds_both_ways() && label_rename_across_files() &&
                   one_grant_for_the_book() && bundled_book_identity()
               ? 0
               : 1;
}
