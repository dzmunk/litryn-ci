/* The files a document names: found in its folder, read once each, composed (cli/project_files.h).
 */
#include "authored_lower.h"
#include "litryn/lexer.h"
#include "project_files.h"
#include "test.h"
#include "test_png_fixture.h"

#include <stdio.h>
#include <string.h>

typedef struct memory_file
{
    const char *path;
    const void *bytes;
    size_t length;
} memory_file;

static const char chapter_one[] = "\\include(\"chapters/two.litryn\")\n\\paginate(one){One.}\n";
static const char chapter_two[] = "\\paginate(two){Two.}\n";
static const char house[] = "\\style(note, font-size: 9pt)\n";

/* A project in memory, and how often each of its files was asked for; the last counts those it
 * does not hold. */
static const memory_file held[] = {{"chapters/one.litryn", chapter_one, sizeof(chapter_one) - 1},
                                   {"chapters/two.litryn", chapter_two, sizeof(chapter_two) - 1},
                                   {"styles/house.litryn", house, sizeof(house) - 1},
                                   {"images/a.png", test_png_bytes, sizeof(test_png_bytes)}};
#define HELD (sizeof(held) / sizeof(held[0]))

typedef struct memory_project
{
    litryn_allocator allocator;
    size_t asked[HELD + 1];
    litryn_result failure; /* What each reading ends with instead; LITRYN_OK for none. */
} memory_project;

static litryn_result read_memory(void *user, const litryn_publishing_dependency *wanted,
                                 litryn_vector *out)
{
    memory_project *project = user;
    size_t i = 0;
    while (i < HELD && strcmp(held[i].path, wanted->path))
    {
        ++i;
    }
    ++project->asked[i];
    if (project->failure != LITRYN_OK || i == HELD)
    {
        return project->failure != LITRYN_OK ? project->failure : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector bytes = {0};
    litryn_result r = litryn_vector_init(&bytes, project->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_append(&bytes, held[i].bytes, held[i].length) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return r;
    }
    *out = bytes;
    return LITRYN_OK;
}

/* A document lowered alone, with the bank its files go into. */
typedef struct opened
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *lowered;
    litryn_library_bank *bank;
} opened;

static litryn_result open_text(litryn_allocator allocator, const char *text, opened *out)
{
    *out = (opened){0};
    litryn_result r = litryn_source_create(allocator, text, strlen(text), &out->source);
    r = r == LITRYN_OK ? litryn_token_stream_create(allocator, &out->tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(allocator, &out->syntax) : r;
    r = r == LITRYN_OK
            ? litryn_token_stream_lex(out->tokens, out->source, litryn_source_revision(out->source))
            : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_parse(out->syntax, out->source, out->tokens,
                                                  litryn_source_revision(out->source))
                       : r;
    r = r == LITRYN_OK ? litryn_authored_lower_full(allocator, out->source, out->syntax,
                                                    (litryn_source_id){11103}, &out->lowered)
                       : r;
    return r == LITRYN_OK ? litryn_library_bank_create(allocator, &out->bank) : r;
}

static void close_text(opened *o)
{
    litryn_library_bank_destroy(o->bank);
    litryn_authored_result_destroy(o->lowered);
    litryn_syntax_tree_destroy(o->syntax);
    litryn_token_stream_destroy(o->tokens);
    litryn_source_destroy(o->source);
}

static const char main_text[] =
    "\\include(\"chapters/one.litryn\")\n\\use(house, file: \"styles/house.litryn\")\n"
    "\\page(p, width: 3in, height: 3in, bleed: 0in){\n"
    "  \\image(\"images/a.png\", x: 0in, y: 0in, width: 1in)\n"
    "  \\image(\"images/none.png\", x: 1in, y: 0in, width: 1in)\n}\n";

/* Files named by the document, by a file it includes, and only one of them not there: each is read
 * once, whatever the rounds, and none again when the document is composed later. */
static void read_once(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    opened o;
    CHECK(open_text(allocator, main_text, &o) == LITRYN_OK);
    memory_project project = {.allocator = allocator};
    litryn_project_files files;
    litryn_project_files_init(&files, allocator, o.bank, read_memory, &project);
    const litryn_project_document document = {
        .source = o.source, .syntax = o.syntax, .id = {11103}, .lowered = o.lowered};
    litryn_library_book book = {0};
    for (int time = 0; time < 2; ++time)
    {
        bool composed = false;
        litryn_publishing_report graph;
        CHECK(litryn_project_files_compose(&files, &document, &book, &composed, &graph) ==
              LITRYN_OK);
        CHECK(composed && graph.outcome == LITRYN_PUBLISHING_READY && book.count == 2);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        CHECK(view.missing_count == 1 && !strcmp(view.missing[0].path, "images/none.png"));
        CHECK(view.use_count == 1 && view.single_story_count == 2);
        litryn_publishing_report_destroy(&graph);
        for (size_t i = 0; i <= HELD; ++i)
        {
            CHECK(project.asked[i] == 1);
        }
    }
    CHECK(litryn_library_bank_count(o.bank) == 3 && litryn_library_bank_asset_count(o.bank) == 1);
    litryn_library_book_destroy(&book);
    litryn_project_files_destroy(&files);
    close_text(&o);
    CHECK(state.live_count == 0);
    puts("PASS project files: each file a document names is read once");
}

/* An included file that is not there is asked for once and then left out, with a reader and without
 * one; a reader's own failure ends the composition and says what it was doing. */
static void refusals(void)
{
    static const char text[] = "\\include(\"chapters/none.litryn\")\n\\paginate(a){A.}\n";
    for (int kind = 0; kind < 3; ++kind)
    {
        test_allocator_state state = {0};
        const litryn_allocator allocator = test_allocator_make(&state);
        opened o;
        CHECK(open_text(allocator, text, &o) == LITRYN_OK);
        memory_project project = {.allocator = allocator,
                                  .failure = kind == 2 ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK};
        litryn_project_files files;
        litryn_project_files_init(&files, allocator, o.bank, kind ? read_memory : NULL, &project);
        const litryn_project_document document = {
            .source = o.source, .syntax = o.syntax, .id = {11103}, .lowered = o.lowered};
        litryn_library_book book = {0};
        bool composed = true;
        litryn_publishing_report graph;
        const litryn_result r =
            litryn_project_files_compose(&files, &document, &book, &composed, &graph);
        CHECK(project.asked[HELD] == (kind ? 1 : 0));
        if (kind == 2)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !strcmp(files.stage, "reading a library"));
            CHECK(!graph.result && !graph.text.last);
        }
        else
        {
            litryn_publishing_view view;
            CHECK(r == LITRYN_OK && composed && graph.outcome == LITRYN_PUBLISHING_READY &&
                  litryn_publishing_get(graph.result, &view) == LITRYN_OK);
            CHECK(view.missing_count == 1 &&
                  view.missing[0].kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING &&
                  view.missing[0].include && !strcmp(view.missing[0].path, "chapters/none.litryn"));
            CHECK(view.problem_count == 1 && view.single_story_count == 1);
        }
        litryn_publishing_report_destroy(&graph);
        litryn_library_book_destroy(&book);
        litryn_project_files_destroy(&files);
        close_text(&o);
        CHECK(state.live_count == 0);
    }
    puts("PASS project files: a missing included file and a failed reading are reported");
}

/* Any allocation may fail: it is reported, what was not read for it is read when the document is
 * composed again, and everything is given back. */
static void allocation_failure(void)
{
    size_t failures = 0;
    for (size_t fail = 1;; fail += fail < 100 ? 1 : 17)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        const litryn_allocator allocator = test_allocator_make(&state);
        opened o;
        litryn_result r = open_text(allocator, main_text, &o);
        const bool open = r == LITRYN_OK;
        memory_project project = {.allocator = allocator};
        litryn_project_files files;
        litryn_project_files_init(&files, allocator, o.bank, read_memory, &project);
        litryn_library_book book = {0};
        for (int time = 0; open && time < 2 && (!time || r != LITRYN_OK); ++time)
        {
            const litryn_project_document document = {
                .source = o.source, .syntax = o.syntax, .id = {11103}, .lowered = o.lowered};
            bool composed = false;
            litryn_publishing_report graph = {0};
            litryn_publishing_view view;
            const litryn_result made =
                litryn_project_files_compose(&files, &document, &book, &composed, &graph);
            r = time ? r : made;
            CHECK(made == LITRYN_OK ||
                  (!time && made == LITRYN_ERROR_OUT_OF_MEMORY && !graph.result));
            if (made == LITRYN_OK)
            {
                CHECK(composed && graph.outcome == LITRYN_PUBLISHING_READY && book.count == 2);
                CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
                CHECK(view.missing_count == 1 && view.use_count == 1 &&
                      view.single_story_count == 2);
            }
            litryn_publishing_report_destroy(&graph);
        }
        const bool done = r == LITRYN_OK && state.attempts < fail;
        CHECK(r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_library_book_destroy(&book);
        litryn_project_files_destroy(&files);
        close_text(&o);
        CHECK(state.live_count == 0);
        if (done)
        {
            break;
        }
        failures += r != LITRYN_OK;
    }
    CHECK(failures > 100);
    puts(
        "PASS project files: every allocation failure tried is reported and leaves nothing undone");
}

/* A file on disk by the path a declaration spells: whole, from the folder of the document; no
 * folder, no file that is not there, none past a file. */
static void read_from_disk(void)
{
    static const char document[] = LITRYN_TEST_ROOT "/examples/book/book.litryn";
    const litryn_project_root root = litryn_project_root_of(document);
    CHECK(root.path == document && root.length == strlen(LITRYN_TEST_ROOT "/examples/book"));
    CHECK(litryn_project_root_of("/top.litryn").length == 0);
    const litryn_project_root here = litryn_project_root_of("beside.litryn");
    CHECK(here.length == 1 && here.path[0] == '.');

    static const struct
    {
        const char *path;
        bool read, present;
    } rows[] = {{"chapters/one.litryn", true, true}, {"book.litryn", true, true},
                {"chapters", false, true},           {"chapters/none.litryn", false, false},
                {"none/one.litryn", false, false},   {"book.litryn/one.litryn", false, false}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            litryn_project_file file;
            const litryn_result r =
                litryn_project_file_read(test_allocator_make(&state), root, rows[i].path, &file);
            const bool whole = state.attempts < fail;
            if (whole)
            {
                CHECK(r == (rows[i].read ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
                CHECK(file.present == rows[i].present);
                CHECK(!strncmp(file.path.bytes, root.path, root.length) &&
                      file.path.bytes[root.length] == '/' &&
                      !strcmp(file.path.bytes + root.length + 1, rows[i].path));
                CHECK(!rows[i].read ||
                      (file.status.size == file.bytes.length && file.bytes.length > 0));
            }
            else
            {
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
            }
            litryn_project_file_release(&file);
            CHECK(state.live_count == 0);
            if (whole)
            {
                break;
            }
        }
    }
    puts("PASS project files: a file is read from the document's folder, by plain folders alone");
}

/* What a path can go on with after a folder: no way out of the project, and nothing where there is
 * no folder. */
static void listed(void)
{
    const litryn_project_root root =
        litryn_project_root_of(LITRYN_TEST_ROOT "/examples/book/book.litryn");

    static const struct
    {
        const char *folder, *names;
    } rows[] = {{"", "book.litryn chapters/ "},
                {"chapters/", "one.litryn two.litryn "},
                {"../", ""},
                {"chapters/../", ""},
                {"/", ""},
                {"chapters//", ""},
                {"none/", ""},
                {"book.litryn/", ""}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            litryn_vector out;
            CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
            const litryn_result r =
                litryn_project_folder_list(test_allocator_make(&state), root, rows[i].folder, &out);
            const bool whole = state.attempts < fail;
            char *names = out.data;
            for (size_t k = 0; k < out.length; ++k)
            {
                names[k] = names[k] ? names[k] : ' ';
            }
            CHECK(r == (whole ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY) && !state.live_count);
            CHECK(!whole || (out.length == strlen(rows[i].names) &&
                             (!out.length || !memcmp(names, rows[i].names, out.length))));
            litryn_vector_destroy(&out);
            if (whole)
            {
                break;
            }
        }
    }
    puts("PASS project files: a folder's names, for the paths that can lead there");
}

int main(void)
{
    read_once();
    refusals();
    allocation_failure();
    read_from_disk();
    listed();
    return 0;
}
