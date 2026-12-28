#include "authored_lower.h"
#include "editor_protocol.h"
#include "editor_session.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "native_scene.h"
#include "pdf_streams.h"
#include "publishing.h"
#include "test.h"
#include "test_inspection_read.h"
#include "test_live_native.h"
#include "test_png_fixture.h"

#include <stdio.h>
#include <string.h>

/* A body of Content, as the text of a document's one paginate. */
#define IN_STORY(body) "\\paginate(main){" body "}\n"
/* Repeated text on every page of one paginate whose text holds a heading. */
#define DECORATED(text) \
    "\\document(decorations:[d])\n\\artwork(d){\\frame(h,x:0.5in,y:0.1in,width:4in,height:0.4in)" \
    "{" text "}}\n\\paginate(main){\\heading(level: 1){A}\n}\n"

/* A two-page PDF, its pages 1in by 1in and 2in by 1in, in `out`: its length. */
static size_t two_page_pdf(char *out, size_t capacity)
{
    static const char *const objects[4] = {
        "<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 72 72] >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 144 72] >>"};
    size_t offsets[5] = {0};
    int n = snprintf(out, capacity, "%%PDF-1.4\n");
    for (size_t k = 0; k < 4; ++k)
    {
        offsets[k + 1] = (size_t)n;
        n += snprintf(out + n, capacity - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1, objects[k]);
    }
    const int xref = n;
    n += snprintf(out + n, capacity - (size_t)n, "xref\n0 5\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 4; ++k)
    {
        n += snprintf(out + n, capacity - (size_t)n, "%010zu 00000 n \n", offsets[k]);
    }
    n += snprintf(out + n, capacity - (size_t)n,
                  "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", xref);
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

/* Complete composition of one source through the session's canonical route. */
static litryn_result compose(const char *source, test_allocator_state *memory,
                             litryn_editor_session **out, litryn_live_report *report)
{
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create_with_files(
        test_allocator_make(memory), 42, &policy, source, strlen(source), NULL, 0, NULL, out);
    /* The project holds one picture, at the path the editor gives its bytes (FIGURE_FILE), and
     * a two-page PDF (TWO_PAGES). */
    r = r != LITRYN_OK
            ? r
            : litryn_editor_session_library_supply(*out, "images/27f45f710ae1d156.png",
                                                   test_png_bytes, sizeof(test_png_bytes));
    char pdf[1024];
    const size_t pdf_length = two_page_pdf(pdf, sizeof(pdf));
    r = r != LITRYN_OK || !pdf_length
            ? r
            : litryn_editor_session_library_supply(*out, "images/two.pdf", pdf, pdf_length);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    r = litryn_editor_session_execute(*out, &command, &receipt);
    return r != LITRYN_OK ? r : litryn_editor_session_prepare(*out, report);
}

/* Whether `source` is refused: its publication refused, or composed with an error standing in,
 * listed (LANGUAGE "Problems and their stand-ins"). */
static bool refuses(const char *source)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    litryn_editor_problem problems[4];
    const size_t listed =
        r == LITRYN_OK ? litryn_editor_session_problems_from(s, &report, 0, problems, 4) : 0;
    bool error = false;
    for (size_t i = 0; i < listed; ++i)
    {
        error |= problems[i].code < 4000;
    }
    const bool refused = r == LITRYN_OK && (report.status != LITRYN_OK || error);
    if (!refused)
    {
        fprintf(stderr, "expected refusal r=%d status=%d: %s\n", (int)r, (int)report.status,
                source);
    }
    litryn_editor_session_destroy(s);
    return refused;
}

/* Whether `source` composes with a problem standing in where it is, listed (LANGUAGE "Problems
 * and their stand-ins"). */
static bool stands_in(const char *source)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    litryn_editor_problem problems[4];
    const bool listed = r == LITRYN_OK && report.status == LITRYN_OK &&
                        litryn_editor_session_problems_from(s, &report, 0, problems, 4) != 0;
    if (!listed)
    {
        fprintf(stderr, "expected a problem standing in r=%d status=%d: %s\n", (int)r,
                (int)report.status, source);
    }
    litryn_editor_session_destroy(s);
    return listed;
}

/* Whether the source-derived index says a story holds a command's call that makes text, which
 * evaluation indexes again on every publication, and one a name that may be a shared value's. */
static bool index_calls(const char *text, bool expected, bool names)
{
    test_allocator_state memory = {0};
    litryn_allocator a = test_allocator_make(&memory);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source)) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, (litryn_source_id){7}, &authored) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){7}, authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    const bool calls = x->calls;
    const litryn_semantic_story *stories = x->stories.data;
    bool story_calls = false;
    bool story_names = false;
    for (size_t i = 0; i < x->stories.length; ++i)
    {
        story_calls = story_calls || stories[i].calls;
        story_names = story_names || stories[i].names;
    }
    litryn_publishing_report_destroy(&graph);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    if (calls != expected || story_calls != expected || story_names != names)
    {
        fprintf(stderr, "calls %d, a story's %d and names %d: %s\n", calls, story_calls,
                story_names, text);
    }
    CHECK(calls == expected && story_calls == expected && story_names == names);
    return true;
}

/* Exact stage-2 facts: logical order, counters, markers and issues, from source only. */
static bool semantics(const char *text, size_t entries, size_t issues, const char *label,
                      const char *number, const char *title)
{
    test_allocator_state memory = {0};
    litryn_allocator a = test_allocator_make(&memory);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source)) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, (litryn_source_id){7}, &authored) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){7}, authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    const size_t read = litryn_semantic_count(x);
    const size_t wrong = litryn_semantic_issue_count(x);
    if (read != entries || wrong != issues)
    {
        fprintf(stderr, "entries=%zu issues=%zu: %s\n", read, wrong, text);
    }
    CHECK(read == entries && wrong == issues);
    if (label)
    {
        const litryn_semantic_entry *e = litryn_semantic_find_label(x, label);
        if (e && (strcmp(e->number, number) || strcmp(e->title, title)))
        {
            fprintf(stderr, "%s: number \"%s\" title \"%s\"\n", label, e->number, e->title);
        }
        CHECK(e && !strcmp(e->number, number) && !strcmp(e->title, title));
    }
    litryn_publishing_report_destroy(&graph);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return true;
}

/* One warning per unfinished figure. A picture without a caption is complete. */
static bool pictureless_figures(void)
{
    const char source[] = IN_STORY("\\figure(a){}\n\n\\figure(b){\n\\caption{test}\n}\n\n"
                                   "\\figure(c){\\rectangle(width:1in,height:1in,fill:black)}\n\n"
                                   "See \\ref(a), \\ref(b) and \\ref(c).");
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK);
    CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_editor_problem problems[4];
    CHECK(litryn_editor_session_problems_from(s, &report, 0, problems, 4) == 2);
    const char *const drafts[] = {"\\figure(a){}", "\\figure(b){\n\\caption{test}\n}"};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(problems[i].code == 4601);
        CHECK(problems[i].from == (size_t)(strstr(source, drafts[i]) - source));
        CHECK(problems[i].to == problems[i].from + strlen(drafts[i]));
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return true;
}

static bool composes(const char *source)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    if (r != LITRYN_OK || report.phase != LITRYN_LIVE_READY || report.status != LITRYN_OK)
    {
        fprintf(stderr, "compose failed r=%d phase=%d status=%d doc=%d: %s\n", (int)r,
                (int)report.phase, (int)report.status, (int)report.document.outcome, source);
        litryn_editor_problem problems[4];
        const size_t n = litryn_editor_session_problems_from(s, &report, 0, problems, 4);
        for (size_t i = 0; i < n; ++i)
        {
            fprintf(stderr, "problem code=%zu %zu..%zu\n", problems[i].code, problems[i].from,
                    problems[i].to);
        }
    }
    const bool ok =
        r == LITRYN_OK && report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
    litryn_editor_session_destroy(s);
    return ok;
}

/* The outline answers from source alone, and a rename is one exact Undo step. */
static bool outline_and_rename(void)
{
    static const char source[] =
        IN_STORY("\\heading(intro, level: 1, numbering: arabic){Intro}\r\nSee \\ref(intro) and "
                 "\\link(intro){there}.\n\n\\heading(more, level: 2, numbering: arabic){More}\n\n"
                 "\\link(\"https://example.org\"){out}\n\n\\equation{x}\n");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 9, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_outline(s, 1, 1048576, &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *text = json.data;
    CHECK(strstr(text, "\"number\":\"1\",\"title\":\"Intro\",\"label\":\"intro\"") != NULL);
    CHECK(strstr(text, "\"number\":\"1.1\",\"title\":\"More\"") != NULL);
    CHECK(strstr(text, "\"url\":true") != NULL);
    /* Every target a reference can name, an equation with no id among them. */
    CHECK(strstr(text, "\"targets\":[{\"kind\":\"heading\",\"label\":\"intro\",\"number\":\"1\","
                       "\"title\":\"Intro\",\"generated\":false") != NULL);
    CHECK(strstr(text, "{\"kind\":\"equation\",\"label\":\"\",\"number\":\"\",\"title\":\"\"") !=
          NULL);
    litryn_vector_destroy(&json);
    CHECK(litryn_editor_session_outline(s, 2, 1048576, &json) == LITRYN_ERROR_REVISION_MISMATCH);

    litryn_editor_command rename = {.sequence = 1,
                                    .revision = 1,
                                    .kind = LITRYN_EDITOR_LABEL_RENAME,
                                    .text = "more",
                                    .length = 4};
    rename.style = "intro";
    litryn_editor_receipt receipt;
    /* A name already declared refuses and is unobservable. */
    CHECK(litryn_editor_session_execute(s, &rename, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == 1);
    ++rename.sequence;
    rename.text = "1bad";
    rename.length = 4;
    CHECK(litryn_editor_session_execute(s, &rename, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK);
    ++rename.sequence;
    rename.text = "start";
    rename.length = 5;
    CHECK(litryn_editor_session_execute(s, &rename, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    static const char renamed[] =
        IN_STORY("\\heading(start, level: 1, numbering: arabic){Intro}\r\nSee \\ref(start) and "
                 "\\link(start){there}.\n\n\\heading(more, level: 2, numbering: arabic){More}\n\n"
                 "\\link(\"https://example.org\"){out}\n\n\\equation{x}\n");
    CHECK(length == strlen(renamed) && !memcmp(bytes, renamed, length));
    litryn_editor_command undo = {.sequence = ++rename.sequence,
                                  .revision = litryn_editor_session_state(s).revision,
                                  .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length == strlen(source) && !memcmp(bytes, source, length));
    litryn_editor_session_destroy(s);
    return true;
}

/* Block content stands wherever block content does (LANGUAGE "Where blocks stand"): a heading in a
 * list item, a cell, a footnote and an endnote is set there and numbered in its level's sequence,
 * in the outline in reading order; after text of its paragraph it is refused there as anywhere. */
static bool headings_where_blocks_stand(void)
{
    static const char source[] =
        IN_STORY("\\heading(level: 1, numbering: arabic){Guide}\n\\list(kind: numbered){\\item{"
                 "\\heading(level: 2, numbering: arabic){Step}\nDo this.}}\n\\table{\\row{\\cell{"
                 "\\heading(level: 2, numbering: arabic){Celled}\nText.} | b}}\nA\\footnote{"
                 "\\heading(level: 2, numbering: arabic){Noted}\nNote.}.\nB\\endnote{"
                 "\\heading(level: 2, numbering: arabic){Ended}\nNote.}.\n\n\\endnotes\n");
    CHECK(composes(source));
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 9, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_outline(s, 1, 1048576, &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *text = json.data;
    /* A footnote's body is read after its text, as each is (the assembly's order); an endnote's
     * where \\endnotes collects it. */
    static const char *const entries[] = {
        "\"number\":\"1\",\"title\":\"Guide\"", "\"number\":\"1.1\",\"title\":\"Step\"",
        "\"number\":\"1.2\",\"title\":\"Celled\"", "\"number\":\"1.3\",\"title\":\"Ended\"",
        "\"number\":\"1.4\",\"title\":\"Noted\""};
    const char *at = text;
    for (size_t i = 0; i < sizeof(entries) / sizeof(*entries); ++i)
    {
        at = strstr(at, entries[i]);
        if (!at)
        {
            fprintf(stderr, "outline entry %zu missing: %s\n", i, text);
            return false;
        }
    }
    litryn_vector_destroy(&json);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    CHECK(stands_in(IN_STORY("\\table{\\row{\\cell{A \\emph{\\heading{H}}} | b}}\n")));
    CHECK(stands_in(IN_STORY("A\\footnote{N \\strong{\\heading{H}}}.\n")));
    puts("PASS a heading stands wherever block content does: in an item, a cell and a note, "
         "numbered in its level's sequence and in the outline; never inside a formatting command");
    return true;
}

/* Ids and targets are subjects, written first without a name or anywhere by their one name
 * (LANGUAGE §2): both spellings set the same page, and a subject written twice is problem 3330 at
 * the second. A rename rewrites the subjects, and a heading's level defaults to 1. */
static bool problem_at(const char *source, const char *at);
static bool same_page(const char *a, const char *b);
static bool different_page(const char *a, const char *b);
static bool twice_at(const char *source, const char *at);
static bool painted_times(const char *source, const char *paint, size_t times);

static bool subjects(void)
{
    CHECK(composes(IN_STORY("\\heading{Level one by default}\n")));
    static const char *const named[][2] = {
        {IN_STORY("\\heading(id: a){A}\n\nSee \\ref(a, show: page).\n"),
         IN_STORY("\\heading(a){A}\n\nSee \\ref(a, show: page).\n")},
        {IN_STORY("\\heading(level: 2, id: a){A}\n\nSee \\ref(a, show: page).\n"),
         IN_STORY("\\heading(a, level: 2){A}\n\nSee \\ref(a, show: page).\n")},
        {IN_STORY("\\heading(a){A}\n\nSee \\ref(show: title, target: a).\n"),
         IN_STORY("\\heading(a){A}\n\nSee \\ref(a, show: title).\n")},
        {IN_STORY("\\heading(a){A}\n\nSee \\link(target: a){it}.\n"),
         IN_STORY("\\heading(a){A}\n\nSee \\link(a){it}.\n")},
        {IN_STORY("\\link(target: \"https://example.org\"){out}\n"),
         IN_STORY("\\link(\"https://example.org\"){out}\n")},
        {IN_STORY("\\contents(depth: 1, of: \\heading)\n\n\\heading{One}\n"),
         IN_STORY("\\contents(\\heading, depth: 1)\n\n\\heading{One}\n")},
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(*named); ++i)
    {
        CHECK(composes(named[i][0]) && same_page(named[i][0], named[i][1]));
    }
    static const char *const twice[][2] = {
        {IN_STORY("\\heading(a, id: b){A}\n"), "id: b"},
        {IN_STORY("\\heading(id: a, id: b){A}\n"), "id: b"},
        {IN_STORY("\\heading(a){A}\n\nSee \\ref(a, target: a).\n"), "target: a)"},
    };
    for (size_t i = 0; i < sizeof(twice) / sizeof(*twice); ++i)
    {
        CHECK(twice_at(twice[i][0], twice[i][1]));
    }
    /* A subject holds what the command takes, by either spelling. */
    CHECK(problem_at(IN_STORY("\\contents(of: 1)\n"), "1)"));
    static const char source[] = IN_STORY("\\heading(a){A}\n\nSee \\ref(a) and \\link(a){it}.\n");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 9, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_outline(s, 1, 1048576, &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    CHECK(strstr(json.data, "\"number\":\"\",\"title\":\"A\",\"label\":\"a\"") ||
          strstr(json.data, "\"title\":\"A\",\"label\":\"a\""));
    litryn_vector_destroy(&json);
    litryn_editor_command rename = {
        .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_LABEL_RENAME, .text = "b", .length = 1};
    rename.style = "a";
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &rename, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    static const char renamed[] = IN_STORY("\\heading(b){A}\n\nSee \\ref(b) and \\link(b){it}.\n");
    CHECK(length == strlen(renamed) && !memcmp(bytes, renamed, length));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    puts("PASS ids and targets are subjects, written first without a name; a heading defaults to "
         "level 1");
    return true;
}

/* SVG bytes painted for a source; more listed entries paint more. */
static bool painted_bytes(const char *source, size_t *out)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    *out = report.svg_bytes;
    litryn_editor_session_destroy(s);
    return true;
}

/* A `\\let` string written as a command is set whole, however long (LANGUAGE §12 "Limits"): 600
 * words paint more than 3000 bytes beyond one word's. */
static bool long_strings_shown(void)
{
    static const char before[] = "\\let(note: \"";
    static const char after[] = "\")\n" IN_STORY("\\note");
    char text[sizeof(before) + 3000 + sizeof(after)];
    size_t painted[2];
    for (unsigned long_note = 0; long_note < 2; ++long_note)
    {
        size_t at = (size_t)snprintf(text, sizeof(text), "%s", before);
        for (unsigned k = 0; k < (long_note ? 600u : 1u); ++k)
        {
            at += (size_t)snprintf(text + at, sizeof(text) - at, "%s", k ? " word" : "word");
        }
        snprintf(text + at, sizeof(text) - at, "%s", after);
        CHECK(painted_bytes(text, &painted[long_note]));
    }
    CHECK(painted[1] > painted[0] + 3000);
    puts("PASS a 3000-byte shared string is set whole as text");
    return true;
}

/* A label is as long as its numbers make it (LANGUAGE §12 "Limits"): a figure numbered 99999 in
 * capital roman numerals, a 105-byte label, paints whole in its caption and in a reference. */
static bool long_labels_shown(void)
{
    size_t painted[2];
    for (unsigned large = 0; large < 2; ++large)
    {
        char text[512];
        snprintf(text, sizeof(text),
                 IN_STORY("\\figure(g, numbering: \"{n:I}\", start: %u){\\rectangle(width: 1in, "
                          "height: 1in, fill: black)\n\\caption{c}}\n\nSee \\ref(g)."),
                 large ? 99999u : 1u);
        CHECK(painted_bytes(text, &painted[large]));
    }
    /* Two labels of 105 bytes where they were one. */
    CHECK(painted[1] >= painted[0] + 2 * 104);
    puts("PASS a 105-byte label paints whole in its caption and a reference");
    return true;
}

/* \\contents composes generated paragraphs before layout; a caret cannot enter them. */
static bool generated_contents(void)
{
    CHECK(composes(IN_STORY("\\contents(depth: 2)\n\n\\heading(level:1,numbering: arabic){One}\n"
                            "\\heading(level:2){Two}\n\\heading(level:3){Three}\n\nBody.\n")));
    CHECK(composes(IN_STORY("\\contents\n\nNo headings yet.\n")));
    CHECK(composes(IN_STORY("\\contents(\\heading)\n\n\\heading{One}\n")));
    CHECK(composes(IN_STORY("\\contents(\\heading, depth: 1)\n\n\\heading{One}\n")));
    CHECK(refuses(IN_STORY("\\contents(depth: 7)\n")));
    CHECK(refuses(IN_STORY("\\contents(levels: 2)\n")));
    CHECK(composes(IN_STORY("\\contents(\\figure)\n")));
    CHECK(refuses(IN_STORY("\\contents(\\figure(level: 2))\n")));
    /* A list of tables; tables have no levels. */
    CHECK(composes(IN_STORY("\\contents(\\table)\n\n\\table{\\caption{One}\n\\row{a | b}}\n")));
    CHECK(composes(IN_STORY("\\contents(\\table, page-numbers: false)\n\nNo tables.\n")));
    CHECK(problem_at(IN_STORY("\\contents(\\table, depth: 2)\n"), "2)"));
    CHECK(refuses(IN_STORY("\\contents(\\table(id: a))\n")));
    CHECK(refuses(IN_STORY("\\contents(\\heading(level: 1))\n")));
    CHECK(refuses(IN_STORY("\\contents(heading)\n")));
    CHECK(stands_in(IN_STORY("\\outline\n"))); /* A call to no command. */
    CHECK(stands_in(IN_STORY("Inline \\emph{\\contents} here.\n")));
    CHECK(refuses(IN_STORY("\\heading(contents: 1){One}\n")));
    /* The generated lines paint, and add no caret stop to the body beneath them. */
    static const char plain[] = IN_STORY("\\heading(level:1){One}\n\nBody.\n");
    static const char listed[] = IN_STORY("\\contents\n\n\\heading(level:1){One}\n\nBody.\n");
    const char *const sources[2] = {plain, listed};
    size_t stops[2], paint[2];
    for (size_t i = 0; i < 2; ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(compose(sources[i], &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
        stops[i] = geometry.count;
        paint[i] = report.svg_bytes;
        litryn_editor_session_destroy(s);
    }
    CHECK(stops[0] == stops[1] && paint[1] > paint[0]);
    /* `contents: false` and a shallower depth each leave an entry out. */
    size_t all, hidden, shallow;
    CHECK(painted_bytes(IN_STORY("\\contents\n\n\\heading{One}\n\n\\heading(level: 2){Two}\n"),
                        &all));
    CHECK(painted_bytes(IN_STORY("\\contents\n\n\\heading{One}\n\n"
                                 "\\heading(level: 2, contents: false){Two}\n"),
                        &hidden));
    CHECK(painted_bytes(IN_STORY("\\contents(depth: 1)\n\n\\heading{One}\n\n"
                                 "\\heading(level: 2){Two}\n"),
                        &shallow));
    CHECK(hidden < all && shallow < all);
    puts("PASS \\contents lists headings to its depth, leaving out contents: false");
    return true;
}

/* The notes of a source in logical order: each note's label then `|`, an `F` before a
 * footnote's; and the counts of the footnote and uncollected-endnote issues. */
static bool note_labels(const char *text, const char *labels, size_t uncollected)
{
    test_allocator_state memory = {0};
    litryn_allocator a = test_allocator_make(&memory);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    CHECK(litryn_source_create(a, text, strlen(text), &source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source)) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, source, syntax, (litryn_source_id){7}, &authored) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(a, source, (litryn_source_id){7}, authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    char got[256] = {0};
    size_t used = 0;
    litryn_semantic_cursor notes = litryn_semantic_from(x, 0, 1u << LITRYN_SEMANTIC_NOTE);
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&notes)) != NULL;)
    {
        const int n =
            snprintf(got + used, sizeof(got) - used, "%s%s|", e->level == 1 ? "F" : "", e->number);
        CHECK(n > 0 && (size_t)n < sizeof(got) - used);
        used += (size_t)n;
    }
    const size_t issues = litryn_semantic_issue_count(x);
    size_t loose = 0;
    for (size_t i = 0; i < issues; ++i)
    {
        loose += litryn_semantic_issue_at(x, i).kind == LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED;
    }
    if (strcmp(got, labels) || loose != uncollected || loose != issues)
    {
        fprintf(stderr, "notes [%s] issues %zu of %zu: %s\n", got, loose, issues, text);
    }
    CHECK(!strcmp(got, labels) && loose == uncollected && loose == issues);
    litryn_publishing_report_destroy(&graph);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    CHECK(!memory.live_count);
    return true;
}

/* Problem `code` is reported, and output is blocked. */
static bool blocked_with(const char *source, size_t code, const char *at)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_native_preflight preflight;
    CHECK(litryn_editor_session_preflight(s, report.revision, report.publication, &preflight) ==
          LITRYN_OK);
    const bool blocked = preflight.blocked != 0;
    litryn_native_preflight_release(&preflight);
    litryn_editor_problem problems[8];
    const size_t n = litryn_editor_session_problems_from(s, &report, 0, problems, 8);
    const size_t want = (size_t)(strstr(source, at) - source);
    bool found = false;
    for (size_t i = 0; i < n; ++i)
    {
        found = found || (problems[i].code == code && problems[i].from == want);
    }
    if (!blocked || !found)
    {
        fprintf(stderr, "expected problem %zu at %zu, blocked %d: %s\n", code, want, blocked,
                source);
    }
    litryn_editor_session_destroy(s);
    return blocked && found;
}

/* Layout lists problem `code` located at `at` (its first occurrence) for `source`, standing in or
 * refusing the whole document, and marks it on page `page` (SIZE_MAX: wherever it does). */
static bool refused_on(const char *source, size_t code, const char *at, size_t page)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK);
    litryn_editor_problem problems[8];
    const size_t n = litryn_editor_session_problems_from(s, &report, 0, problems, 8);
    const size_t want = (size_t)(strstr(source, at) - source);
    bool found = false;
    for (size_t i = 0; i < n; ++i)
    {
        found = found || (problems[i].code == code && problems[i].from == want &&
                          (page == SIZE_MAX || (problems[i].marked && problems[i].page == page)));
    }
    if (!found)
    {
        fprintf(stderr, "expected problem %zu at %zu, status %d:", code, want, (int)report.status);
        for (size_t i = 0; i < n; ++i)
        {
            fprintf(stderr, " %zu@%zu marked %d on %zu", problems[i].code, problems[i].from,
                    problems[i].marked, problems[i].page);
        }
        fprintf(stderr, ": %s\n", source);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return found;
}

static bool refused_with(const char *source, size_t code, const char *at)
{
    return refused_on(source, code, at, SIZE_MAX);
}

/* Each written margin is a text receiver, including the text of a page key.
 * A block there must compose without its source standing in for it. */
static bool margin_blocks(void)
{
    static const char numbered[] =
        "\\document(margin: 2in, header: {\\heading(numbering: arabic){Repeat}}, "
        "footer: {\\list(kind: numbered, start: 7){\\item{North}\\item{South}}})\n"
        "\\paginate(t){\\heading(a, numbering: arabic){Chapter}\nOne.\n\n\\break(page)\n\nTwo.}\n";
    static const char running[] =
        "\\document(margin: 2in, header: {\\heading(numbering: arabic){Repeat}}, "
        "footer: {\\ref(\\heading(level: 1), which: last, show: title)})\n"
        "\\paginate(t){\\heading(numbering: arabic){Chapter}\nOne.}\n";
    static const char *const documents[] = {
        "\\document(margin: 1.5in, header: {\\block(align: end){Top \\page-number}}, "
        "footer: {\\list{\\item{Bottom}}})\n\\paginate(t){One.\n\n\\break(page)\n\nTwo.}\n",
        "\\paginate(t, margin: 1.5in, header: (first: {\\list{\\item{One}}}, rest: "
        "{\\quote{Two}}), "
        "footer: (first: {\\block{\\strong{End}}}, rest: {\\verbatim{Words}})){"
        "One.\n\n\\break(page)\n\nTwo.}\n",
        "\\page(p, margin: 1.5in, header: {\\heading{Top}}, "
        "footer: (rest: {\\block{\\list{\\item{Bottom}}}})){}\n",
        "\\document(margin: 2in)\n\\paginate(t){One.\n\n"
        "\\page(p, header: {\\table{\\row{First | Last}}}, "
        "footer: {\\list(kind: numbered){\\item{Insert}}}){}\n\nTwo.}\n",
        "\\artwork(head){\\frame(area: header){\\list(kind: numbered){\\item{Top}}}}\n"
        "\\paginate(t, margin: 2in, decorations: head){Text.}\n",
        "\\paginate(t, margin: 2in, header: {\\table{\\row{One | \\blankline | "
        "\\blankline\\ellipse(anchor: free, width: 9mm, height: 6mm)}}}){Text.}\n",
        /* A command must have its written text even before its first page exists. */
        "\\command(x, returns: blocks){return doc.heading{body=\"Made\",numbering=\"arabic\"}}\n"
        "\\paginate(t, margin: 2in, header: (first: none, rest: "
        "{\\x})){One.\n\n\\break(page)\n\nTwo.}\n",
        "\\command(x){return doc.text('Word')}\n"
        "\\artwork(other){\\frame(area: footer){Not used.}}\n"
        "\\artwork(head){\\frame(area: header){\\list{\\item{\\x}}}}\n"
        "\\paginate(t, margin: 2in, decorations: head){Text.}\n",
        "\\command(x){error('unused')}\n"
        "\\artwork(head){\\frame(area: header){\\list{\\item{\\x}}}}\n"
        "\\paginate(t){Text.}\n",
        "\\paginate(t, margin: 2in, footer: {One\\endnote{Here.}\\endnotes}){Text.}\n", numbered,
        running};
    for (size_t i = 0; i < sizeof(documents) / sizeof(*documents); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(compose(documents[i], &memory, &s, &report) == LITRYN_OK);
        CHECK(report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_problem problem;
        CHECK(!litryn_editor_session_problems_from(s, &report, 0, &problem, 1));
        if (documents[i] == numbered || documents[i] == running)
        {
            litryn_vector json = {0};
            CHECK(litryn_editor_session_outline(s, report.revision, 1048576, &json) == LITRYN_OK);
            CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
            CHECK(strstr(json.data, "\"number\":\"1\",\"title\":\"Chapter\"") &&
                  !strstr(json.data, "Repeat"));
            litryn_vector_destroy(&json);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    /* The running head reads the body, even when the header has a heading of the same level. */
    CHECK(same_page(
        running,
        "\\document(margin: 2in, header: {\\heading(numbering: arabic){Repeat}}, "
        "footer: {Chapter})\n\\paginate(t){\\heading(numbering: arabic){Chapter}\nOne.}\n"));
    /* The list reads its own counters and styles, while only the body goes into the outline. */
    CHECK(semantics(numbered, 4, 0, "a", "1", "Chapter"));
    CHECK(different_page(
        "\\paginate(t, margin: 2in, header: {\\list(kind: numbered){\\item{A}}}){Text.}",
        "\\paginate(t, margin: 2in, header: {\\list(kind: numbered, start: "
        "7){\\item{A}}}){Text.}"));
    CHECK(same_page(
        "\\style(for: \\list(kind: numbered), numbering: \"Part {n}\")\n"
        "\\paginate(t, margin: 2in, footer: {\\list(kind: numbered){\\item{A}}}){Text.}",
        "\\paginate(t, margin: 2in, footer: {\\list(kind: numbered, numbering: \"Part {n}\")"
        "{\\item{A}}}){Text.}"));
    /* The receiver can also be inherited, selected by key, or hold other blocks. */
    CHECK(refused_with("\\document(header: {\\block{Before.\\break(page)After.}})\n"
                       "\\paginate(t){Text.}\n",
                       3323, "\\break(page)"));
    CHECK(refused_with("\\page(p, footer: (first: {\\list{\\item{First\\break(column)Last}}})){}\n",
                       3323, "\\break(column)"));
    CHECK(refused_with("\\paginate(t, footer: (rest: {Next\\break(frame)Last})){Text.}\n", 3323,
                       "\\break(frame)"));
    CHECK(refused_with("\\paginate(t, header: {\\emph{\\block{Bad}}}){Text.}\n", 3320, "\\block"));
    CHECK(refused_with("\\page(p, footer: (rest: {\\strong{\\list{\\item{Bad}}}})){}\n", 3320,
                       "\\list"));
    CHECK(refused_with("\\paginate(t, header: {\\emph{\\quote{Bad}}}){Text.}\n", 3320, "\\quote"));
    CHECK(refused_with("\\paginate(t, footer: {\\strong{\\blankline}}){Text.}\n", 3320,
                       "\\blankline"));
    CHECK(refused_with("\\paginate(t, header: {He\\footnote{}ad}){Text.}\n", 3301, "\\footnote"));
    CHECK(refused_with("\\page(p, footer: {One\\footnote{Here.}}){}\n", 3301, "\\footnote"));
    CHECK(refused_with("\\artwork(head){\\frame(area: header){He\\footnote{Here.}ad}}\n"
                       "\\paginate(t, decorations: head){Text.}\n",
                       3301, "\\footnote"));
    CHECK(refused_with("\\paginate(t, footer: {One\\endnote{Here.}}){Text.}\n", 2004, "\\endnote"));
    CHECK(refused_with("\\command(note){return doc.footnote{body=\"Here.\"}}\n"
                       "\\paginate(t, header: {One\\note}){Text.}\n",
                       3301, "\\note"));
    return true;
}

/* Footnotes and endnotes (LANGUAGE §8): two counters in reading order, "{n}" by default, a
 * `for:` style's or the note's own numbering, `start:`, a restart at the headings a format reads;
 * an endnote is collected by an \\endnotes after it in its own text; footnotes compose. */
/* An empty item's or note's caret line is as deep as its marker's or label's line: in a frame of
 * every height from 20pt to 80pt, the empty body composes, is overset or is refused exactly as the
 * same body holding one letter is (LANGUAGE "Notes"). */
static bool empty_body_as_typed(const char *before, const char *after)
{
    for (unsigned height = 20; height <= 80; ++height)
    {
        litryn_live_report reports[2];
        for (int typed = 0; typed < 2; ++typed)
        {
            char source[512];
            const int n = snprintf(source, sizeof(source),
                                   "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                                   "width:3in,height:%upt)}\n\\story(s,through:[a]){%s%s%s}\n",
                                   height, before, typed ? "X" : "", after);
            CHECK(n > 0 && (size_t)n < sizeof(source));
            test_allocator_state memory = {0};
            litryn_editor_session *s = NULL;
            CHECK(compose(source, &memory, &s, &reports[typed]) == LITRYN_OK);
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count);
        }
        if (reports[0].phase != reports[1].phase || reports[0].status != reports[1].status ||
            reports[0].document.outcome != reports[1].document.outcome)
        {
            fprintf(stderr, "empty %s|%s at %upt: phase %d/%d status %d/%d outcome %d/%d\n", before,
                    after, height, (int)reports[0].phase, (int)reports[1].phase,
                    (int)reports[0].status, (int)reports[1].status,
                    (int)reports[0].document.outcome, (int)reports[1].document.outcome);
            CHECK(false);
        }
    }
    return true;
}

static bool notes(void)
{
    CHECK(note_labels(IN_STORY("A\\endnote(first, start: 5, numbering: roman){x}"
                               "\\endnote(second, numbering: roman, start: 9){y}"
                               "\\endnote{z}\n\n\\endnotes\n"),
                      "v|ix|10|", 0));
    CHECK(note_labels(IN_STORY("A\\endnote{x} b\\endnote{y}.\n\n\\endnotes\n"), "1|2|", 0));
    CHECK(note_labels("\\style(for: \\endnote, numbering: symbols)\n" IN_STORY(
                          "A\\endnote{a}\\endnote{b}\\endnote{c}\\endnote{d}\\endnote{e}"
                          "\\endnote{f}\\endnote{g}\n\n\\endnotes\n"),
                      "*|\xe2\x80\xa0|\xe2\x80\xa1|\xc2\xa7|\xe2\x80\x96|\xc2\xb6|**|", 0));
    CHECK(note_labels(IN_STORY("A\\endnote{x}\\endnote(start: 5){y}\\endnote{z}\n\n\\endnotes\n"),
                      "1|5|6|", 0));
    CHECK(note_labels(IN_STORY("A\\endnote{x}\\endnote(numbering: roman){y}\n\n\\endnotes\n"),
                      "1|ii|", 0));
    CHECK(note_labels("\\style(for: \\heading(level: 1), numbering: arabic)\n"
                      "\\style(for: \\endnote, numbering: \"{1}.{n}\")\n" IN_STORY(
                          "\\heading{A}\n\nx\\endnote{a}y\\endnote{b}\n\n\\heading{B}\n\n"
                          "z\\endnote{c}\n\n\\endnotes\n"),
                      "1.1|1.2|2.1|", 0));
    CHECK(note_labels("\\style(n, numbering: alpha)\n" IN_STORY(
                          "A\\endnote(style: n){x}\\endnote{y}\n\n\\endnotes\n"),
                      "a|2|", 0));
    CHECK(note_labels(
        "\\style(for: \\endnote, numbering: none)\n" IN_STORY("A\\endnote{x}\n\n\\endnotes\n"), "|",
        0));
    /* Footnotes count apart. */
    CHECK(note_labels(IN_STORY("A\\footnote{a}\\endnote{b}\\footnote{c}\n\n\\endnotes\n"),
                      "F1|1|F2|", 0));
    CHECK(note_labels(
        "\\style(for: \\footnote, numbering: symbols)\n" IN_STORY("A\\footnote{a}\\footnote{b}\n"),
        "F*|F\xe2\x80\xa0|", 0));
    /* An endnote no \\endnotes after it in its own text collects. */
    CHECK(note_labels(IN_STORY("A\\endnote{x}.\n"), "1|", 1));
    CHECK(note_labels(IN_STORY("A\\endnote{x}\n\n\\endnotes\n\nB\\endnote{y}\n"), "1|2|", 1));
    CHECK(note_labels("\\paginate(a){\\endnotes\n\nA\\endnote{x}\n}\n"
                      "\\paginate(b){\\endnotes\n}\n",
                      "1|", 1));
    /* The counter runs through the document's texts in reading order. */
    CHECK(note_labels("\\paginate(a){A\\endnote{x}\n\n\\endnotes\n}\n"
                      "\\paginate(b){B\\endnote{y}\\endnote{z}\n\n\\endnotes\n}\n",
                      "1|2|3|", 0));
    /* A figure in an endnote's body is counted where the note is set, after the text's own. */
    CHECK(semantics(IN_STORY("A\\endnote{\\figure(in){\\caption{In.}}}\n\n"
                             "\\figure(out){\\caption{Out.}}\n\n\\endnotes\n"),
                    6, 0, "in", "Figure 2", "In."));
    /* A block scope of its own in a list item or quote takes the item's indent. */
    CHECK(composes(IN_STORY("\\quote{\\verbatim{x}}\n")));
    CHECK(composes(IN_STORY("\\list{\\item{\\block{x}}}\n")));
    /* A footnote's body is entered after its text whatever \\endnotes the text holds, once, in
     * its own text only. */
    CHECK(semantics(IN_STORY("A\\footnote{\\figure(fn){\\caption{In.}}}\\endnote{x}\n\n"
                             "\\endnotes\n"),
                    5, 0, "fn", "Figure 1", "In."));
    CHECK(semantics("\\paginate(a){A\\footnote{\\figure(fn){\\caption{In.}}}\n}\n"
                    "\\paginate(b){B.\n}\n",
                    3, 0, "fn", "Figure 1", "In."));
    CHECK(composes(IN_STORY("A\\endnote{x\n\n\\list{\\item{one}}}\n\n\\endnotes\n")));
    CHECK(composes(IN_STORY("\\heading{Title\\endnote{x}}\n\nBody.\n\n\\endnotes\n")));
    CHECK(composes(IN_STORY("\\endnotes\n\nNo notes.\n")));
    CHECK(composes("\\style(mark, color: (r: 200, g: 0, b: 0))\n"
                   "\\style(for: \\endnote, font-size: 9pt, mark-style: mark)\n" IN_STORY(
                       "A\\endnote{x}\\endnote(mark-style: mark){y}\n\n\\endnotes\n")));
    /* \\endnotes stands alone; notes do not nest; options are the note's own. */
    CHECK(refuses(IN_STORY("A\\endnote{x}\n\nText \\emph{\\endnotes} here.\n")));
    CHECK(refuses(IN_STORY("A\\endnote{B\\endnote{c}}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(level: 2){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(numbering: bogus){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(start: 0){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(mark-style: nope){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote{x}\n\n\\endnotes(depth: 2)\n")));
    CHECK(refuses("\\style(for: \\endnote, mark-style: nope)\n" IN_STORY("A.\n")));
    CHECK(refuses("\\style(for: \\endnote(level: 2), font-size: 9pt)\n" IN_STORY("A.\n")));
    /* A located problem that blocks output: an endnote nothing collects, also in a document whose
     * calls make an evaluated index. */
    CHECK(blocked_with(IN_STORY("A\\endnote{x}.\n"), 2004, "\\endnote"));
    CHECK(blocked_with("\\command(y){ return doc.text('y') }\n" IN_STORY("A\\endnote{x}\\y.\n"),
                       2004, "\\endnote"));
    /* The footnote area is its text owner's (LANGUAGE "Notes"): `footnote-rule:` merges by part
     * over \\document's over the defaults, a colour alone is its paint and `none` drops it;
     * `footnote-space:` is the space above the area. The defaults written out paint what their
     * absence does. */
#define NOTED(document, owner) \
    "\\document(width: 2.5in, height: 1.5in, margin: 0.25in" document ")\n\\paginate(main" owner \
    "){A\\footnote{The note.} b c d e f g h i j k l m n o p q r s t u v w x y z a b c d e f g " \
    "h i j k l m n o p q r s t u v w x y z a b c d e f g h i j k l m n o p q r s t u v w x y " \
    "z.}\n"
    CHECK(same_page(NOTED("", ""),
                    NOTED(", footnote-rule: (paint: black, width: 0.5pt, length: 30mm, gap: 4pt), "
                          "footnote-space: 8pt",
                          "")));
    CHECK(same_page(
        NOTED(", footnote-rule: (paint: (r: 200, g: 0, b: 0))", ", footnote-rule: (width: 2pt)"),
        NOTED("", ", footnote-rule: (paint: (r: 200, g: 0, b: 0), width: 2pt)")));
    CHECK(same_page(NOTED("", ", footnote-rule: (r: 200, g: 0, b: 0)"),
                    NOTED("", ", footnote-rule: (paint: (r: 200, g: 0, b: 0))")));
    CHECK(same_page(NOTED(", footnote-rule: none", ", footnote-rule: (length: 40mm)"),
                    NOTED("", ", footnote-rule: (length: 40mm)")));
    CHECK(same_page(NOTED(", footnote-space: 20pt", ""), NOTED("", ", footnote-space: 20pt")));
    CHECK(different_page(NOTED("", ""), NOTED("", ", footnote-space: 20pt")));
    CHECK(different_page(NOTED("", ""), NOTED(", footnote-rule: none", "")));
    CHECK(different_page(NOTED("", ""), NOTED("", ", footnote-rule: (length: column)")));
    CHECK(different_page(NOTED("", ""), NOTED("", ", footnote-rule: (gap: 1pt)")));
    /* One rule over each area's notes, an area opening with a note carried there included. */
    CHECK(painted_times(
        "\\document(width: 5in, height: 3.2in, margin: 0.3in)\n"
        "\\paginate(main, columns: 2, gutter: 0.2in, footnote-rule: (r: 200, g: 0, b: 0)){The "
        "harbour is sheltered by two breakwaters, the north one running out from the lighthouse "
        "and the south one from the old customs house, and between their heads the fairway is "
        "buoyed on both sides\\footnote{Red cans to port and green cones to starboard going in, "
        "each with a number painted on it that is repeated on the chart, and the first of them "
        "with a light that can be seen for two miles on a clear night and hardly at all in the fog "
        "that comes in with an easterly wind.}, red cans to port and green cones to starboard "
        "going in. The quay runs along the whole of the western side\\footnote{Rebuilt after the "
        "storm.}, and the boats lie along it two and three abreast in the summer.}\n",
        "#c80000", 2));
    /* A story and a frame with its own text take them too; a frame a story runs through sets
     * the story's text and takes none (3368). Each value out of range is 3366 where written, and
     * a box on a note 3367 at its option. */
    CHECK(different_page("\\story(s,through:[f]){A\\footnote{n} b.}\n\\page(p,width:3in,"
                         "height:3in){\\frame(f,x:0in,y:0in,width:2in,height:2in)}\n",
                         "\\story(s,through:[f],footnote-rule:none){A\\footnote{n} b.}\n\\page(p,"
                         "width:3in,height:3in){\\frame(f,x:0in,y:0in,width:2in,height:2in)}\n"));
    CHECK(different_page("\\page(p,width:3in,height:3in){\\frame(x:0in,y:0in,width:2in,height:"
                         "2in){A\\footnote{n} b.}}\n",
                         "\\page(p,width:3in,height:3in){\\frame(x:0in,y:0in,width:2in,height:"
                         "2in,footnote-rule:(length:column)){A\\footnote{n} b.}}\n"));
    CHECK(refused_with("\\story(s,through:[f]){A\\footnote{n}}\n\\page(p,width:3in,height:3in){"
                       "\\frame(f,x:0in,y:0in,width:2in,height:2in,footnote-rule:none)}\n",
                       3368, "footnote-rule:none"));
    CHECK(refused_with(NOTED("", ", footnote-rule: 3pt"), 3366, "3pt"));
    CHECK(refused_with(NOTED("", ", footnote-rule: (width: 0pt)"), 3366, "0pt"));
    CHECK(refused_with(NOTED("", ", footnote-rule: (dash: [1pt])"), 3366, "dash:"));
    CHECK(refused_with(NOTED(", footnote-space: 1em", ""), 3366, "1em"));
    CHECK(refused_with("\\style(for: \\footnote, fill: (r: 200, g: 0, b: 0))\n" NOTED("", ""), 3367,
                       "(r: 200"));
    CHECK(refused_with("\\style(n, inset: (top: 2pt))\n"
                       "\\paginate(main){A\\footnote(style: n){The note.} b.}\n",
                       3367, "(top: 2pt)"));
#undef NOTED
    /* A paragraph one line longer than a column with widows: 2, and one that fills a column but
     * for its last line's footnote, which takes the room that line needs: the first column ends
     * early, so the last gets two lines. */
    CHECK(composes(
        "\\style(base,leading:14pt,space-before:0pt,space-after:0pt,orphans:2,widows:2)\n"
        "\\paginate(a,width:3in,height:2.4in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(base){one\\newline()two\\newline()three\\newline()four\\newline()five"
        "\\newline()six\\newline()seven\\newline()eight\\newline()nine\\newline()ten}\n}\n"));
    CHECK(composes(
        "\\style(base,leading:14pt,space-before:0pt,space-after:0pt,orphans:2,widows:2)\n"
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt)\n"
        "\\paginate(a,footnote-space:6pt,width:3in,height:2.4in,margin:0.25in,columns:2,gutter:0."
        "2in){"
        "\\block(base){one\\newline()two\\newline()three\\newline()four\\newline()five"
        "\\newline()six\\newline()seven\\newline()eight\\newline()nine\\footnote{A note.}}\n}\n"));
    /* Text wrap: problems 3119, 3121 and 3122, each located; a wrap on an object in its line or
     * on a figure is refused at it, and an object with a wrap and no line after it stands in its
     * own line, listed at it. */
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:1in,"
                       "height:1in,wrap:bounds,wrap-side:middle)}\n",
                       3119, "middle"));
    CHECK(refused_with("\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
                       "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,"
                       "height:3in)}\n\\story(s,through:[a]){A \\group(width:1in,"
                       "height:1in,wrap:bounds){\\tag} B.}\n",
                       3308, "bounds"));
    CHECK(refused_with("\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
                       "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,"
                       "height:3in)}\n\\story(s,through:[a]){A.\n\n\\figure(anchor:top,"
                       "wrap:jump){\\tag}\n\nB.}\n",
                       3351, "jump"));
    /* What a group in a line or a figure holds stands there with it: its own wrap is 3120. */
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,"
                       "height:3in)}\n\\story(s,through:[a]){A \\group(width:1in,height:1in)"
                       "{\\rectangle(width:0.5in,height:0.5in,wrap:bounds)} B.}\n",
                       3120, "bounds"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,"
                       "height:3in)}\n\\story(s,through:[a]){\\figure{\\group(width:1in,"
                       "height:1in){\\ellipse(width:0.5in,height:0.5in,wrap:jump)}\n"
                       "\\caption{C}}}\n",
                       3120, "jump"));
#define WRAP_LAST \
    "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n" \
    "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)}\n" \
    "\\story(s,through:[a]){A.\n\n\\tag(anchor:top,wrap:jump)}\n"
    CHECK(stands_in(WRAP_LAST) && refused_with(WRAP_LAST, 3352, "\\tag"));
#undef WRAP_LAST
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:1in,"
                       "height:1in,wrap:\\ellipse(width:1in,height:1in))}\n",
                       3121, "\\ellipse"));
    /* An outline W3 does not follow yet (3158): a line's, at its value. */
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\line(x:1in,y:1in,to:(x:1in,y:1in),"
                       "wrap:outline)}\n",
                       3158, "outline"));
    CHECK(refused_with(
        "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,wrap:bounds)}\n"
        "\\story(s,through:[a]){A.\n\n\\list{\\item{One}}}\n",
        3161, "One"));
    /* Beside a wrap each its own: a list (above), a drop cap, a first line's style and
     * balanced columns; a list in a shaped frame stays 3122. */
#define BESIDE(columns, text) \
    "\\style(c,drop-cap:2)\n\\style(o,font-weight:700)\n\\style(f,first-line-style:o)\n" \
    "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in" columns \
    ")\n\\rectangle(x:1in,y:1in,width:1in,height:1in,wrap:bounds)}\n\\story(s,through:[a]){" text \
    "}\n"
    CHECK(refused_with(BESIDE("", "A.\n\n\\block(c){Capped text.}"), 3162, "Capped"));
    CHECK(refused_with(BESIDE("", "A.\n\n\\block(f){Styled first.}"), 3163, "Styled"));
    CHECK(
        refused_with(BESIDE(",columns:2,column-balance:true", "First.\n\nSecond."), 3164, "First"));
#undef BESIDE
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                       "shape:\\ellipse(width:3in,height:3in))}\n"
                       "\\story(s,through:[a]){A.\n\n\\list{\\item{One}}}\n",
                       3122, "One"));
    /* Footnotes beside a wrap: a wrap reaching into its column's notes, at the note's text
     * (3159). An object at its column's top moving lines into a wrap: at the object, 3160. */
    CHECK(refused_with(
        "\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:3in,width:2in,height:0.4in,wrap:bounds)}\n"
        "\\story(s,through:[a]){Text\\footnote{A note.}.}\n",
        3159, "A note"));
#define EDGE_LOREM \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation.\n\n"
    CHECK(refused_with(
        "\\document(orphans:0,widows:0)\n"
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.6in)}\n"
        "\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:1.3in,width:2in,height:0.6in,wrap:bounds)}\n"
        "\\page(q,width:5in,height:4in){\\frame(b,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
        "\\story(s,through:[a,b]){" EDGE_LOREM EDGE_LOREM
        "\\group(anchor:top,width:1in,height:0.6in){\\tag}\n\n" EDGE_LOREM "End.}\n",
        3160, "\\group(anchor:top"));
#undef EDGE_LOREM
    /* Shaped frames: a box option with `shape:`, at the option. */
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:2in,"
                       "shape:\\ellipse(width:2in,height:2in)){A.}}\n",
                       3134, "width:2in,shape"));
    /* A frame's vertical-align: a word it has not, other than top in a shaped frame, and on a path
     * (3135), at the value or the option; and other than top where its lines cannot move, at its
     * value (3165), which leaves them at the top: beside a wrap, on the baseline grid, with a
     * spanning paragraph, and justified with a table or a drop cap. */
#define ALIGNED(options, page, text) \
    "\\style(c,drop-cap:2)\n\\style(g,baseline-grid-align:true)\n\\style(w,span:all)\n" \
    "\\document(baseline-grid:12pt)\n\\page(p,width:4in,height:4in){\\frame(a,x:0.5in," \
    "y:0.5in,width:3in,height:3in" options ")" page "}\n\\story(s,through:[a]){" text "}\n"
    CHECK(refused_with(ALIGNED(",vertical-align:middle", "", "A."), 3165, "middle"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                       "shape:\\ellipse(width:3in,height:3in),vertical-align:center){A.}}\n",
                       3165, "center"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                       "along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"
                       "vertical-align:bottom){A.}}\n",
                       3135, "vertical-align:bottom"));
    CHECK(refused_with(ALIGNED(",vertical-align:bottom",
                               "\\rectangle(x:1in,y:3in,width:1in,height:0.5in,wrap:bounds)", "A."),
                       3165, "bottom"));
    CHECK(refused_with(ALIGNED(",vertical-align:center", "", "A.\n\n\\block(g){On the grid.}"),
                       3165, "center"));
    CHECK(refused_with(ALIGNED(",columns:2,vertical-align:center", "", "A.\n\n\\block(w){Across.}"),
                       3165, "center"));
    CHECK(refused_with(ALIGNED(",vertical-align:justify", "", "A.\n\n\\table{\\row{B | C}}"), 3165,
                       "justify"));
    CHECK(refused_with(ALIGNED(",vertical-align:justify", "", "\\block(c){Capped text.}"), 3165,
                       "justify"));
    /* A header's lines stand at its foot and a footer's at its top, whatever wraps there: an
     * object of the page, a decoration's, and one written in the text. */
#define OVER_MARGINS "\\rectangle(x:1in,y:0in,width:2in,height:4in,fill:black,wrap:bounds)"
    CHECK(
        composes("\\page(p,width:4in,height:4in,header:{Head},footer:{Foot}){" OVER_MARGINS "}\n"));
    CHECK(composes("\\document(width:4in,height:4in,header:{Head},footer:{Foot})\n"
                   "\\artwork(tide){" OVER_MARGINS "}\n\\paginate(t,decorations:[tide]){A.}\n"));
    CHECK(composes("\\paginate(t,width:4in,height:4in,header:{Head},footer:{Foot}){A.\n\n"
                   "\\rectangle(anchor:above,x:1in,y:-0.7in,width:1in,height:1in,fill:black,"
                   "wrap:bounds)\nB.}\n"));
#undef OVER_MARGINS
    /* A frame's first-baseline (3166): a word it has not, a negative length (a value's kind),
     * other than ascent in a shaped frame and beside a wrap, at its value; on a path (3135). */
    CHECK(refused_with(ALIGNED(",first-baseline:middle", "", "A."), 3166, "middle"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                       "shape:\\ellipse(width:3in,height:3in),first-baseline:leading){A.}}\n",
                       3166, "leading"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,"
                       "along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)},"
                       "first-baseline:leading){A.}}\n",
                       3135, "first-baseline:leading"));
    CHECK(refused_with(ALIGNED(",first-baseline:cap-height",
                               "\\rectangle(x:1in,y:3in,width:1in,height:0.5in,wrap:bounds)", "A."),
                       3166, "cap-height"));
#undef ALIGNED
    /* Auto-size (`grow`): a wrap reaching the grown frame,
     * at its grow option, else the frame (3176); an object at its column's bottom likewise; a
     * wrap below where it grows to reaches nothing, and an object at its column's top stays. */
#define GROWN(options, page, text) \
    "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.5in)}\n" \
    "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in" options "){" text \
    "}" page "}\n"
    CHECK(refused_with(
        GROWN(",grow:down", "\\rectangle(x:1in,y:0.6in,width:1in,height:0.5in,wrap:bounds)", "A."),
        3176, "grow:down"));
    CHECK(refused_with(
        GROWN("", "\\rectangle(x:1in,y:0.6in,width:1in,height:0.5in,wrap:bounds)", "A."), 3176,
        "(a,"));
    CHECK(composes(GROWN("", "\\rectangle(x:1in,y:3in,width:1in,height:0.5in,wrap:bounds)", "A.")));
    CHECK(refused_with(
        GROWN("", "", "A.\n\n\\group(anchor:bottom,width:1in,height:0.5in){\\tag}\n\nB."), 3176,
        "(a,"));
    CHECK(composes(GROWN("", "", "A.\n\n\\group(anchor:top,width:1in,height:0.5in){\\tag}\n\nB.")));
#undef GROWN
    /* Text on a path: a box option, an effect T1 does not set, a path
     * option without a path, a reach past the path, two subpaths, each where written (3135); a
     * strike, underline, overline, link and paragraph box bend with it. */
#define ALONG_ARC "\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)}"
    /* A turned table cell (`rotation`): a list in one is refused where it starts in it (3155); a
     * strike, a line, a link, a footnote's mark and bold text turn with it, and an unturned cell
     * beside it takes them all. */
#define TURNED(cell) \
    IN_STORY("\\table{\\row{A \\underline{u} | \\cell(rotation: 180deg){" cell "}}}\n")
    CHECK(composes(TURNED("x \\strike{struck}")));
    CHECK(composes(TURNED("x \\format(overline: true){lined}")));
    CHECK(composes(TURNED("x \\link(\"https://example.org\"){linked}")));
    CHECK(refused_with(TURNED("\\list{\\item{Listed}}"), 3155, "Listed"));
    CHECK(composes(TURNED("x\\footnote{n} \\strong{bold}")));
#undef TURNED
    /* An inline picture stands in its line in a body row's cell, upright or turned, and in a
     * header or footer row, repeated with it (composition_output objects_in_any_text). */
#define PICTURE "\\group(width:2mm,height:2mm){\\dot}"
#define DOT_ART "\\artwork(dot){\\rectangle(x:0in,y:0in,width:2mm,height:2mm)}\n"
    CHECK(composes(DOT_ART IN_STORY("\\table{\\row{A " PICTURE
                                    " | \\cell(rotation: 90deg){B " PICTURE "}}}\n")));
    CHECK(composes(DOT_ART IN_STORY("\\table(header-rows: 1){\\row{H | I}\n\\row{"
                                    "\\cell(rotation: 180deg){B " PICTURE "} | C}}\n")));
    CHECK(composes(DOT_ART IN_STORY("\\table(header-rows: 1){\\row{H " PICTURE " | I}\n"
                                    "\\row{B | C}}\n")));
    CHECK(composes(DOT_ART IN_STORY("\\table(footer-rows: 1){\\row{B | C}\n\\row{"
                                    "\\cell(rotation: 90deg){F " PICTURE "} | I}}\n")));
#undef DOT_ART
#undef PICTURE
    /* A quarter turn is as deep as its widest line, with or without its row's least height, and
     * spans rows: refused at its text with a footnote, or with lines that do not fit across its
     * column (3155). */
#define QUARTER(row, cell) \
    IN_STORY("\\table(column-widths: [8mm, 1fr]){\\row" row "{\\cell(rotation: 90deg" cell \
             "} | b}\n\\row{c | d}}\n")
    CHECK(composes(QUARTER("", "){Unset")));
    CHECK(composes(QUARTER("(min-height: 2pt)", "){Low")));
    CHECK(composes(IN_STORY("\\table{\\row(min-height: 9mm){\\cell(rotation: 90deg, row-span: "
                            "2){Spanning} | b}\n\\row{c}}\n")));
    CHECK(refused_with(QUARTER("(min-height: 9mm)", "){Noted\\footnote{n}"), 3155, "Noted"));
    CHECK(refused_with(QUARTER("", "){Many\\newline()lines\\newline()never\\newline()fit\\newline()"
                                   "across\\newline()it"),
                       3155, "Many"));
    CHECK(composes(QUARTER("(min-height: 9mm)", "){Side")));
    /* Its lines end at hard breaks alone, so its first line's style covers all of its one line. */
    CHECK(composes("\\style(lead, font-size: 9pt)\n" QUARTER(
        "", "){\\block(first-line-style: lead){All of one line}")));
    /* A cell's paragraphs that neither open nor close it: beside a deeper first cell, a list's
     * items and the paragraph after them in a later cell, and a quarter turn's middle one. */
    CHECK(
        composes(IN_STORY("\\table{\\row{\\cell{a\n\nb\n\nc} | \\cell{One\n\nTwo\n\nThree}}}\n")));
    CHECK(composes(
        IN_STORY("\\table{\\row{a | \\cell{\\list{\\item{One}\n\\item{Two}}\n\nAfter}}}\n")));
    CHECK(composes(IN_STORY("\\table{\\row{\\cell(rotation: 90deg){Up\n\nMid\n\nTop} | b}}\n")));
    /* A quarter turn closing its row, its lines stacked deeper than its row: what follows, a
     * row or the text after the table, starts at the row's end, not below the stack. */
    CHECK(composes(IN_STORY("\\table{\\row{a | \\cell(rotation: 90deg){A\\newline()B\\newline()C"
                            "\\newline()D}}}\n\nAfter.\n")));
    CHECK(composes(IN_STORY("\\table{\\row{a | \\cell(rotation: 270deg){A\\newline()B\\newline()"
                            "C\\newline()D}}\n\\row{e | f}}\n")));
    CHECK(composes(IN_STORY("\\table{\\row{a | \\cell{One\n\nTwo\\footnote{n}\n\nThree}}}\n")));
    /* An empty item and an empty endnote hold one caret line between their braces. */
    CHECK(composes(IN_STORY("\\list{\\item{a}\n\\item{}}\n")));
    CHECK(composes(IN_STORY("A\\endnote{}\\endnote{} b.\n\n\\endnotes\n")));
    /* Its caret line is as deep as the marker's or label's line: an empty footnote under the
     * default style, and an empty item or endnote at a column's foot. */
    CHECK(composes(IN_STORY("A\\footnote{} b.\n")));
    CHECK(empty_body_as_typed("One line.\n\n\\list{\\item{a}\n\\item{", "}}"));
    CHECK(empty_body_as_typed("A\\endnote{}\\endnote{", "} b.\n\n\\endnotes"));
    CHECK(empty_body_as_typed("A\\footnote{", "} b."));
    /* A list in a quarter-turned cell is refused at its item, as half over, in a row's first cell
     * or another. */
    CHECK(refused_with(QUARTER("", "){\\list{\\item{Listed}}"), 3155, "Listed"));
    CHECK(refused_with(
        IN_STORY("\\table{\\row{a | \\cell(rotation: 270deg){\\list{\\item{Listed}}}}}\n"), 3155,
        "Listed"));
#undef QUARTER
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,columns:2,"
                       "along:" ALONG_ARC "){A.}}\n",
                       3135, "columns:2"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                       ",path-effect:wave){A.}}\n",
                       3135, "wave"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                       ",path-align:middle){A.}}\n",
                       3135, "middle"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:2in,"
                       "height:1in,path-side:bottom){A.}}\n",
                       3135, "path-side:bottom"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                       ",path-end:4in){A.}}\n",
                       3135, "4in){A"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:"
                       "\\path{\\move(x:0in,y:0in) \\to(x:1in,y:0in) \\move(x:0in,y:1in) "
                       "\\to(x:1in,y:1in)}){A.}}\n",
                       3135, "\\path{"));
    CHECK(composes("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   ",path-effect:skew){A \\strike{struck} \\underline{under} "
                   "\\format(overline:(dash:[1pt])){over}.}}\n"));
    CHECK(composes("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   "){A \\link(\"https://example.org\"){linked}.}}\n"));
    CHECK(composes("\\style(boxed, fill: (r: 200, g: 200, b: 200), inset: 1mm)\n"
                   "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   "){\\block(boxed){Boxed}}}\n"));
    CHECK(composes("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   ",path-side:bottom,path-start:0.5in){Along.}}\n"));
    CHECK(composes("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   ",path-align:center,path-effect:gravity){Along.}}\n"));
#undef ALONG_ARC
    /* Not yet beside footnotes: a problem at the object (3096), which stands at its anchor line. */
    CHECK(refused_with("\\artwork(m){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
                       "\\paginate(a,width:3in,height:2.4in,margin:0.25in){A\\footnote{N}.\n\n"
                       "\\group(width:1in,height:0.5in,anchor:bottom){\\m}\n\nB.\n}\n",
                       3096, "\\group"));
    /* Footnotes compose, also with an evaluated index. */
    CHECK(composes(IN_STORY("A\\footnote{x}.\n")));
    CHECK(composes("\\command(y){ return doc.text('y') }\n" IN_STORY("A\\footnote{x}\\y.\n")));
    puts("PASS notes: two counters, numbering and restarts, \\endnotes collection, located "
         "refusals");
    return true;
}

/* Where the figure and the pinned artwork are painted. */
typedef struct painted
{
    size_t pages, figure, art, caption;
    bool art_found, blank_stop;
} painted;

static bool observe(litryn_editor_session *s, painted *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_native_preflight preflight;
    CHECK(litryn_editor_session_preflight(s, report.revision, report.publication, &preflight) ==
              LITRYN_OK &&
          !preflight.blocked);
    *out = (painted){.pages = preflight.pages};
    litryn_native_preflight_release(&preflight);
    for (size_t page = 0; page < out->pages; ++page)
    {
        litryn_vector svg = {0};
        CHECK(litryn_editor_session_proof(s, report.revision, report.publication, false, page,
                                          SIZE_MAX, false, &svg) == LITRYN_OK);
        CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
        static const char mark[] = "<svg data-image=\"";
        for (const char *at = strstr(svg.data, mark); at; at = strstr(at + 1, mark))
        {
            /* The fields are its source, digest and then exact Q31.32 inch x, y, ...; only
             * the artwork starts at x:1in, the figure at the 0.75in default margin. */
            const char *digest = strstr(at, "27f45f71");
            CHECK(digest != NULL);
            const bool art = !strncmp(digest + 65, "4294967296 ", 11);
            if (art)
            {
                out->art = page;
                out->art_found = true;
            }
            else
            {
                out->figure = page;
            }
        }
        litryn_vector_destroy(&svg);
    }
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.count);
    /* The caption is the story's last text; the object paragraph has no stop at all. */
    out->caption = test_cell(snap.interaction, geometry.count - 1).page;
    for (size_t i = 0; i < geometry.count; ++i)
    {
        out->blank_stop = out->blank_stop ||
                          test_cell(snap.interaction, i).kind == LITRYN_NATIVE_EDIT_BLANK_PARAGRAPH;
    }
    return true;
}

/* Refused, located where `at` first stands in the source. */
/* A problem at `at`: a call in text with an option or value in error stands as its bytes, the
 * problem listed there (LANGUAGE "Problems and their stand-ins"); what does not stand in refuses
 * there. */
static bool problem_at(const char *source, const char *at)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    const size_t want = (size_t)(strstr(source, at) - source);
    litryn_editor_problem problems[4];
    const size_t listed = r == LITRYN_OK && report.status == LITRYN_OK
                              ? litryn_editor_session_problems_from(s, &report, 0, problems, 4)
                              : 0;
    bool stands_in = false;
    for (size_t i = 0; i < listed; ++i)
    {
        stands_in |= problems[i].code < LITRYN_PUBLISHING_WARNING_BASE && problems[i].from == want;
    }
    const bool located =
        r == LITRYN_OK && (stands_in || (report.status != LITRYN_OK && report.document.has_origin &&
                                         report.document.origin.start == want));
    if (!located)
    {
        fprintf(stderr, "expected refusal at %zu, got r=%d status=%d at %zu (%d): %s\n", want,
                (int)r, (int)report.status, report.document.origin.start,
                (int)report.document.has_origin, source);
    }
    litryn_editor_session_destroy(s);
    return located;
}

/* Refused as a subject written twice (3330), at `at`. */
static bool twice_at(const char *source, const char *at)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    const size_t want = (size_t)(strstr(source, at) - source);
    /* A call in text stands in whole, its problem listed (LANGUAGE "Problems and their
     * stand-ins"); elsewhere the publication refuses at it. */
    litryn_editor_problem problems[4];
    const size_t listed =
        r == LITRYN_OK ? litryn_editor_session_problems_from(s, &report, 0, problems, 4) : 0;
    bool stands_in = false;
    for (size_t i = 0; i < listed; ++i)
    {
        stands_in |= problems[i].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                             LITRYN_PUBLISHING_HINT_SUBJECT_TWICE &&
                     problems[i].from == want;
    }
    const bool located =
        r == LITRYN_OK && ((report.status == LITRYN_OK && stands_in) ||
                           (report.status != LITRYN_OK && report.native_has_origin &&
                            report.native_origin_start == want &&
                            report.publishing_hint == LITRYN_PUBLISHING_HINT_SUBJECT_TWICE));
    if (!located)
    {
        fprintf(stderr, "expected 3330 at %zu, got status %d at %zu hint %d: %s\n", want,
                (int)report.status, report.native_origin_start, (int)report.publishing_hint,
                source);
    }
    litryn_editor_session_destroy(s);
    return located;
}

#define FIGURE_ART \
    "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:1,g:2,b:3))}\n"
#define FIGURE_FILE "\"images/27f45f710ae1d156.png\""
/* An image picture: its group's box and fit, the image at its natural size inside. */
#define FIGURE_IMAGE(options, image) "\\group(width:1in,height:1in" options "){\\image(" image ")}"

/* How many times `text` is in `bytes`. */
static size_t occurrences(const litryn_vector *bytes, const char *text)
{
    const size_t n = strlen(text);
    size_t found = 0;
    for (size_t i = 0; i + n <= bytes->length; ++i)
    {
        found += !memcmp((const char *)bytes->data + i, text, n);
    }
    return found;
}

/* Whether the structure element whose type `element` names (its first) says `entry`, before the
 * next element's type. */
static bool element_says(const litryn_vector *bytes, const char *element, const char *entry)
{
    const char *data = bytes->data;
    const size_t n = strlen(element);
    const size_t m = strlen(entry);
    size_t i = 0;
    while (i + n <= bytes->length && memcmp(data + i, element, n))
    {
        ++i;
    }
    for (i += n; i + 4 <= bytes->length && memcmp(data + i, "/S /", 4); ++i)
    {
        if (i + m <= bytes->length && !memcmp(data + i, entry, m))
        {
            return true;
        }
    }
    return false;
}

/* A session's facts and PDF as they stand now. */
static bool facts_and_pdf(litryn_editor_session *s, const litryn_live_report *report,
                          litryn_vector *facts, litryn_vector *pdf)
{
    CHECK(litryn_editor_session_facts(s, report->revision, report->publication, 1 << 24, facts) ==
          LITRYN_OK);
    CHECK(litryn_editor_session_proof(s, report->revision, report->publication, true, SIZE_MAX,
                                      1 << 24, false, pdf) == LITRYN_OK);
    return true;
}

/* A Figure is in its figure's language, whichever paragraph opens its tag: here a caption written
 * before its picture, in a language of its own, opens it, and the picture's paragraph, sealed in
 * another chunk's records, shares the tag as it is. After an edit the session's facts and PDF are
 * a cold session's. */
static bool figure_language_from_its_caption(void)
{
    const char *const sources[2] = {
        IN_STORY("Before.\n\n\\block(language:\"fr\"){\\figure(f){\n"
                 "\\caption(language:\"de\"){Eine Bildunterschrift.}\n"
                 "\\image(" FIGURE_FILE ",width:1in,alt:\"Un carre\")\n}}\n\nAfter.\n"),
        IN_STORY("Before.\n\n\\block(language:\"fr\"){\\figure(f){\n"
                 "\\caption(language:\"de\"){Eine Bildunterschrift.}\n"
                 "\\image(" FIGURE_FILE ",width:1in,alt:\"Un carre\")\n}}\n\nAfterX.\n")};
    test_allocator_state memory[2] = {{0}};
    litryn_editor_session *s[2] = {NULL, NULL};
    litryn_live_report report[2];
    litryn_vector facts[2] = {{0}};
    litryn_vector pdf[2] = {{0}};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(compose(sources[0], &memory[i], &s[i], &report[i]) == LITRYN_OK &&
              report[i].phase == LITRYN_LIVE_READY && report[i].status == LITRYN_OK);
    }
    /* Session 0 is edited; session 1 is made cold from the edited source. */
    const size_t at = (size_t)(strstr(sources[0], "After.") - sources[0]) + 5;
    const litryn_editor_source_change change = {at, at, "X", 1};
    litryn_editor_command edit = {.sequence = 2,
                                  .revision = report[0].revision,
                                  .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                  .changes = &change,
                                  .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s[0], &edit, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s[0], &report[0]) == LITRYN_OK &&
          report[0].phase == LITRYN_LIVE_READY && report[0].status == LITRYN_OK);
    litryn_editor_session_destroy(s[1]);
    s[1] = NULL;
    CHECK(compose(sources[1], &memory[1], &s[1], &report[1]) == LITRYN_OK &&
          report[1].phase == LITRYN_LIVE_READY && report[1].status == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(facts_and_pdf(s[i], &report[i], &facts[i], &pdf[i]));
        /* The Figure in the figure's French, its Caption in its own German. */
        litryn_vector objects;
        CHECK(pdf_streams_expand(pdf[i].data, pdf[i].length, &objects));
        const bool tagged = occurrences(&objects, "/S /Figure ") == 1 &&
                            occurrences(&objects, "/S /Caption ") == 1 &&
                            element_says(&objects, "/S /Figure ", "/Lang (fr) ") &&
                            element_says(&objects, "/S /Caption ", "/Lang (de) ") &&
                            occurrences(&objects, "/Lang (") == 3; /* And the document's. */
        litryn_vector_destroy(&objects);
        CHECK(tagged);
    }
    CHECK(facts[0].length == facts[1].length &&
          !memcmp(facts[0].data, facts[1].data, facts[0].length));
    CHECK(pdf[0].length == pdf[1].length && !memcmp(pdf[0].data, pdf[1].data, pdf[0].length));
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&facts[i]);
        litryn_vector_destroy(&pdf[i]);
        litryn_editor_session_destroy(s[i]);
        CHECK(memory[i].live_count == 0);
    }
    return true;
}

/* A figure's body holds its picture, a \group around an \image of a file or around one use of
 * an artwork, and at most one \caption, above or below as written. Anything else refuses where it
 * stands; the figure keeps only its id and counter. */
static bool figure_forms(void)
{
    CHECK(composes(FIGURE_ART IN_STORY(
        "A.\n\n\\figure(f){\\group(width:1in,height:1in,alt:\"Dot\"){\\dot}\n\\caption{C.}}\n")));
    CHECK(composes(FIGURE_ART IN_STORY(
        "A.\n\n\\figure(f){\n\\caption{Above.}\n"
        "\\group(width:1in,height:0.5in){\n-- a comment\n\\dot\n}\n}\n\nB.\n")));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure{\\group(width:1in,height:1in){\\dot}}\n")));
    /* Removed figure options are simply unknown. */
    CHECK(problem_at(IN_STORY("\\figure(f, resource:pic, width:1in, height:1in){"
                              "\\caption{C.}}\n"),
                     "resource:pic,"));
    /* The id and the picture's file are subjects, written first or by their names. */
    CHECK(same_page(IN_STORY("\\figure(id: f){" FIGURE_IMAGE("", FIGURE_FILE) "}\n"),
                    IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE) "}\n")));
    CHECK(same_page(IN_STORY("\\figure(f){" FIGURE_IMAGE("", "file: " FIGURE_FILE) "}\n"),
                    IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE) "}\n")));
    /* A picture names its file: `resource:` is unknown there too. */
    CHECK(problem_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",resource:pic") "}\n"),
                     "resource:pic"));
    /* A picture group fits, aligns and clips its image or its use, as any group fits its children
     * (LANGUAGE "Figures"), into the box it needs for that. */
    CHECK(composes(IN_STORY("\\figure(f){" FIGURE_IMAGE(",fit:contain", FIGURE_FILE) "}\n")));
    CHECK(composes(IN_STORY("\\figure(f){" FIGURE_IMAGE(
        ",fit:cover,content-align:top-left,clip:bounds,alt:\"A\"", FIGURE_FILE) "}\n")));
    CHECK(composes(
        IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",sha256:\"27f45f710ae1d"
                                                             "156a4710b694c25f2774f8475b8817d9d690"
                                                             "afe2716a81ab019\"") "}\n")));
    CHECK(
        problem_at(IN_STORY("\\figure(f){" FIGURE_IMAGE(",fit:fill", FIGURE_FILE) "}\n"), "fill"));
    CHECK(problem_at(IN_STORY("\\figure(f){" FIGURE_IMAGE(",content-align:top", FIGURE_FILE) "}\n"),
                     "top)"));
    CHECK(problem_at(IN_STORY("\\figure(f){" FIGURE_IMAGE(",clip:box", FIGURE_FILE) "}\n"), "box"));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in,fit:contain){"
                                       "\\dot}}\n")));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\group(width:2in,height:1in,fit:cover,"
                                       "content-align:top-left,clip:bounds){\\dot}}\n")));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(fit:contain){\\dot}}\n"), "contain"));
    /* A bare image is its own picture, at its file's size or scaled in proportion by one length,
     * and so is a use of an artwork written directly, which takes its alternative text too; the
     * figure owns its anchor (LANGUAGE §5, §8). */
    CHECK(composes(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ")}\n")));
    CHECK(composes(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:1in,alt:\"A\")\n"
                            "\\caption{C.}}\n")));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\caption{C.}\n\\dot(alt:\"Dot\")}\n")));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\dot}\n")));
    CHECK(problem_at(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:1in,height:1in)}\n"),
                     "1in)}"));
    CHECK(problem_at(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",anchor:top)}\n"), "anchor:"));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\dot(width:1in)}\n")));
    /* Both lengths: the graph, which draws a sized use, finds the problem at the second. */
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\dot(height:2in,width:1in)}\n"),
                     "width:1in)}"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\dot\\dot}\n"), "\\dot}"));
    /* Elsewhere in text a use written directly stands in its line unless its anchor says
     * otherwise (anchored_uses), and an unknown name is an unknown command there too. */
    CHECK(composes(FIGURE_ART IN_STORY("A \\dot B.\n")));
    /* It is no call: its story is indexed from source alone, never again by evaluation; a call to
     * a command that makes text in its text is still one. A name no artwork has may show a shared
     * value, whether one has it, a command that makes no text, or nothing. */
    CHECK(index_calls(FIGURE_ART IN_STORY("A \\dot B \\dot(alt:\"Dot\").\n"), false, false));
    CHECK(index_calls(FIGURE_ART IN_STORY("A \\dot B \\nosuch.\n"), false, true));
    CHECK(index_calls(FIGURE_ART "\\let(edition:3)\n" IN_STORY("A \\dot B \\edition.\n"), false,
                      true));
    CHECK(index_calls(FIGURE_ART
                      "\\command(dots){return doc.space()}\n" IN_STORY("A \\dot B \\dots.\n"),
                      true, true));
    CHECK(index_calls(FIGURE_ART
                      "\\command(dots,returns:length){return 3}\n" IN_STORY("A \\dot B \\dots.\n"),
                      false, true));
    CHECK(index_calls(FIGURE_ART IN_STORY("A \\dots B.\n"), false, true));
    /* A use is a leaf: what its body holds is no heading of the text. */
    CHECK(semantics(FIGURE_ART IN_STORY("\\heading{A}\n\nX \\dot{\\heading{B}} Y\n\n"
                                        "\\heading{C}\n"),
                    2, 0, NULL, NULL, NULL));
    /* In text, an image's and a use's `style:` names their object style: its wrap wraps nothing
     * there, so the line is as without it; a name no style has is refused at it. */
    CHECK(same_page(FIGURE_ART "\\style(w,wrap:bounds,wrap-gap:6pt)\n" IN_STORY(
                        "A \\dot(style:w) B \\image(" FIGURE_FILE ",height:9pt,style:w).\n"),
                    FIGURE_ART "\\style(w,wrap:bounds,wrap-gap:6pt)\n" IN_STORY(
                        "A \\dot B \\image(" FIGURE_FILE ",height:9pt).\n")));
    CHECK(problem_at(FIGURE_ART IN_STORY("A \\dot(alt:\"D\",style:nope) B.\n"), "nope)"));
    CHECK(problem_at(IN_STORY("A \\image(" FIGURE_FILE ",height:9pt,style:nope) B.\n"), "nope)"));
    CHECK(refuses(IN_STORY("\\figure(f){\\nothing}\n")));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f, artwork:dot){\\group(width:1in,height:1in){"
                                         "\\dot}}\n"),
                     "artwork:"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f, alt:\"A\"){\\group(width:1in,height:1in){"
                                         "\\dot}}\n"),
                     "alt:"));
    CHECK(pictureless_figures());
    /* A second picture or caption, text or another command is refused where written. */
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}"
                                         "\\group(width:2in,height:1in){\\dot}}\n"),
                     "\\group(width:2in"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}"
                                         "\\caption{A.}\\caption{B.}}\n"),
                     "\\caption{B.}"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot} "
                                         "Words}\n"),
                     "Words}"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}"
                                         "\\strong{x}}\n"),
                     "\\strong"));
    /* The picture's own options: unknown ones, and its box, both lengths or neither (LANGUAGE
     * §5: neither is its picture's natural size), refused at the one written. */
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in,area:bleed){"
                                         "\\dot}}\n"),
                     "area"));
    CHECK(
        problem_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",x:1in") "}\n"), "x:1in"));
    CHECK(problem_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",width:1in") "}\n"),
                     "width:1in)"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in){\\dot}}\n"), "1in)"));
    CHECK(problem_at(IN_STORY("\\figure(f){\\group(height:1in){\\image(" FIGURE_FILE ")}}\n"),
                     "1in)"));
    CHECK(problem_at(IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\image}}\n"), "\\image"));
    CHECK(problem_at(
        IN_STORY("\\figure(f){\\group(width:0in,height:1in){\\image(" FIGURE_FILE ")}}\n"), "0in"));
    /* What a picture names must be there: a missing file, or no path at all, refuses with the
     * graph, at the picture (test_shared_values). */
    CHECK(refuses(IN_STORY("\\figure(f){" FIGURE_IMAGE("", "\"images/gone.png\"") "}\n")));
    CHECK(refuses(IN_STORY("\\figure(f){" FIGURE_IMAGE("", "gone") "}\n")));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\gone}}\n"),
                     "\\gone"));
    /* A group holds exactly one use, written as the bare name. */
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){"
                                         "\\dot(x:1in)}}\n"),
                     "\\dot(x"));
    CHECK(problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){"
                                         "\\dot\\dot}}\n"),
                     "\\dot}"));
    CHECK(
        problem_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){x}}\n"), "x}}"));

    /* A figure's picture is never a call: with nothing to run, no grant is needed. */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        static const char figured[] = FIGURE_ART IN_STORY(
            "A.\n\n\\figure(f){\\caption{Above.}\n\\group(width:1in,height:1in){\\dot}}\n");
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 5, &policy,
                                                      figured, sizeof(figured) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_trusted(s) && litryn_editor_session_authorized(s));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_session_destroy(s);
    }
    puts("PASS figure forms: picture and caption in either order, located refusals");
    return true;
}

/* The placement contract: text moves the figure and its caption, and a page written after it in
 * the text follows the page the figure lands on, which fills normally; deleting the page's
 * artwork leaves the page;
 * Undo restores exact source and both behaviours. A figure paragraph is never a caret. */
static bool placement_acceptance(void)
{
    static const char source[] =
        "\\paginate(body){Opening.\n"
        "\n"
        "\\figure(fig){" FIGURE_IMAGE(",fit:contain", FIGURE_FILE) "\\caption{Under it.}}\n"
                                                                   "\n"
                                                                   "\\page(plate){\n"
                                                                   "  \\image(" FIGURE_FILE
                                                                   ",x:1in,y:1in,width:2in)\n"
                                                                   "}\n"
                                                                   "\n"
                                                                   "Closing.}\n";
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 77, &policy, source,
                                                  strlen(source), NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "images/27f45f710ae1d156.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    litryn_editor_receipt receipt;
    litryn_u64 sequence = 0;
    litryn_editor_command trust = {
        .sequence = ++sequence, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &trust, &receipt) == LITRYN_OK);
    painted first;
    CHECK(observe(s, &first));
    CHECK(first.pages == 2 && first.figure == 0 && first.caption == 0 && first.art_found &&
          first.art == 1 && !first.blank_stop);

    /* Figure fields are checked source writes; each is one Undo step. */
    {
        const struct
        {
            unsigned field;
            const char *value;
            litryn_result expected;
            const char *written;
        } cases[] = {
            {LITRYN_EDITOR_FIGURE_WIDTH, "2in", LITRYN_OK, "width:2in,"},
            {LITRYN_EDITOR_FIGURE_WIDTH, "0in", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_EDITOR_FIGURE_HEIGHT, "1in + 1in", LITRYN_OK, "height:1in + 1in,"},
            {LITRYN_EDITOR_FIGURE_HEIGHT, "1in, x: 1in", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_EDITOR_FIGURE_ALT, "\"A \\\"quoted\\\" view\"", LITRYN_OK,
             /* The picture, its group, holds it. */
             ",fit:contain,alt:\"A \\\"quoted\\\" view\"){\\image("},
            {LITRYN_EDITOR_FIGURE_ALT, "A view", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_EDITOR_FIGURE_ID, "other", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_EDITOR_FIGURE_ALIGN, "end", LITRYN_OK, "\\figure(fig, align: end){"},
            /* An alignment that is its own without one is not written. */
            {LITRYN_EDITOR_FIGURE_ALIGN, "center", LITRYN_OK, NULL},
            {LITRYN_EDITOR_FIGURE_ANCHOR, "inline", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
        };

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            const litryn_u64 before = litryn_editor_session_state(s).revision;
            litryn_editor_command set = {.sequence = ++sequence,
                                         .revision = before,
                                         .kind = LITRYN_EDITOR_FIGURE_SET,
                                         .furniture_field = cases[i].field,
                                         .text = cases[i].value,
                                         .length = strlen(cases[i].value)};
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK);
            CHECK(receipt.status == cases[i].expected);
            /* A refusal names one of the catalogue's problems, or none. */
            CHECK(!receipt.refusal_problem ||
                  (receipt.status != LITRYN_OK &&
                   receipt.refusal_problem > LITRYN_PUBLISHING_HINT_PROBLEM_BASE &&
                   receipt.refusal_problem < LITRYN_PUBLISHING_WARNING_BASE));
            if (cases[i].written)
            {
                size_t size = 0;
                const unsigned char *now = litryn_editor_session_bytes(s, &size);
                char copy[2048];
                CHECK(size < sizeof(copy));
                memcpy(copy, now, size);
                copy[size] = 0;
                CHECK(strstr(copy, cases[i].written) != NULL);
                litryn_editor_command undo = {.sequence = ++sequence,
                                              .revision = litryn_editor_session_state(s).revision,
                                              .kind = LITRYN_EDITOR_UNDO};
                CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
            }
            else
            {
                CHECK(litryn_editor_session_state(s).revision == before);
            }
        }
    }

    /* An alt text of any length: 3000 characters, a quote every tenth, then replaced by another as
     * long; two Undo steps restore the bytes. */
    {
        size_t size = 0;
        const unsigned char *now = litryn_editor_session_bytes(s, &size);
        const size_t original = size;
        static char alt[2][3303];
        for (size_t k = 0; k < 2; ++k)
        {
            size_t used = 0;
            alt[k][used++] = '"';
            for (size_t i = 0; i < 3000; ++i)
            {
                if (i % 10 == 9)
                {
                    alt[k][used++] = '\\';
                }
                alt[k][used++] = i % 10 == 9 ? '"' : (char)('a' + (i + k) % 26);
            }
            alt[k][used++] = '"';
            const litryn_u64 before = litryn_editor_session_state(s).revision;
            litryn_editor_command set = {.sequence = ++sequence,
                                         .revision = before,
                                         .kind = LITRYN_EDITOR_FIGURE_SET,
                                         .furniture_field = LITRYN_EDITOR_FIGURE_ALT,
                                         .text = alt[k],
                                         .length = used};
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            now = litryn_editor_session_bytes(s, &size);
            bool found = false;
            for (size_t at = 0; !found && at + 4 + used <= size; ++at)
            {
                found = !memcmp(now + at, "alt:", 4) && !memcmp(now + at + 4, alt[k], used);
            }
            CHECK(found);
            /* What lists the figure lists it whole. */
            litryn_live_report report;
            litryn_vector outline = {0};
            litryn_vector objects = {0};
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            CHECK(litryn_editor_session_outline(s, report.revision, 1u << 20, &outline) ==
                      LITRYN_OK &&
                  outline.length > used &&
                  litryn_editor_session_text_objects(s, report.revision, 1u << 20, &objects) ==
                      LITRYN_OK &&
                  objects.length > used);
            litryn_vector_destroy(&outline);
            litryn_vector_destroy(&objects);
        }
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_editor_command undo = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }
        (void)litryn_editor_session_bytes(s, &size);
        CHECK(size == original);
    }

    /* The document's identity: a checked write into \document (added when absent), one Undo
     * step per field; replay is exact and a changed payload under the same sequence refused. */
    {
        const struct
        {
            unsigned field;
            const char *value;
            litryn_result expected;
            const char *written;
        } cases[] = {
            {0, "Lower \"Reach\"", LITRYN_OK, "\\document(title: \"Lower \\\"Reach\\\"\")"},
            {3, " river, survey,, ", LITRYN_OK, "keywords: [\"river\", \"survey\"]"},
            /* Empty where there is none is no change. */
            {1, "", LITRYN_OK, NULL},
            {3, "", LITRYN_OK, NULL},
            {4, "x", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {2, "tab\x01", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            /* The paper's colour and the slug (LANGUAGE §5, §7). */
            {7, "white", LITRYN_OK, "paper: white"},
            {8, "0.25", LITRYN_OK, "slug: 0.25in"},
            {7, "paper", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {8, "", LITRYN_OK, NULL},
        };

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            const litryn_u64 before = litryn_editor_session_state(s).revision;
            litryn_editor_command set = {.sequence = ++sequence,
                                         .revision = before,
                                         .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                         .furniture_field = cases[i].field,
                                         .text = cases[i].value,
                                         .length = strlen(cases[i].value)};
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK);
            CHECK(receipt.status == cases[i].expected);
            if (!cases[i].written)
            {
                CHECK(litryn_editor_session_state(s).revision == before);
                continue;
            }
            size_t size = 0;
            const unsigned char *now = litryn_editor_session_bytes(s, &size);
            char copy[2048];
            CHECK(size < sizeof(copy));
            memcpy(copy, now, size);
            copy[size] = 0;
            CHECK(strstr(copy, cases[i].written) != NULL);
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            set.furniture_field ^= 1;
            CHECK(litryn_editor_session_execute(s, &set, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            litryn_editor_command undo = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && litryn_editor_session_state(s).revision > before);
        }
        /* A field has no length limit: a description of 4096 bytes, every eighth a quote, is
         * written whole, escaped, in one step that one Undo takes back. */
        static char longest[4097];
        for (size_t k = 0; k + 1 < sizeof(longest); ++k)
        {
            longest[k] = k % 8 == 7 ? '"' : 'a';
        }
        const litryn_u64 before = litryn_editor_session_state(s).revision;
        size_t size_before = 0;
        (void)litryn_editor_session_bytes(s, &size_before);
        litryn_editor_command set = {.sequence = ++sequence,
                                     .revision = before,
                                     .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                     .furniture_field = 2,
                                     .text = longest,
                                     .length = sizeof(longest) - 1};
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
        size_t size = 0;
        const unsigned char *now = litryn_editor_session_bytes(s, &size);
        static const char escaped[] = "aaaaaaa\\\"aaaaaaa\\\"";
        size_t found = 0;
        for (size_t at = 0; at + sizeof(escaped) - 1 <= size; ++at)
        {
            found += !memcmp(now + at, escaped, sizeof(escaped) - 1);
        }
        CHECK(size >= size_before + 4096 + 512 && found == 4096 / 8 - 1);
        litryn_editor_command undo = {.sequence = ++sequence,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        (void)litryn_editor_session_bytes(s, &size);
        CHECK(size == size_before);
    }

    /* Page numbering and counter styles: checked writes, one Undo step each, exact replay and a
     * changed payload under the same sequence refused. */
    {
        const struct
        {
            litryn_editor_command_kind kind;
            const char *owner;
            unsigned field, level;
            const char *value, *written;
        } cases[] = {
            {LITRYN_EDITOR_PAGE_NUMBERING, "body", 0, 0, "roman", "numbering: roman"},
            {LITRYN_EDITOR_PAGE_NUMBERING, "plate", 1, 0, "5", "start: 5"},
            {LITRYN_EDITOR_COUNTER_STYLE, "", 1, 2, "Part {n:A}",
             "\\style(for: \\heading(level: 2), numbering: \"Part {n:A}\")"},
            {LITRYN_EDITOR_COUNTER_STYLE, "", 2, 0, "none",
             "\\style(for: \\figure, numbering: none)"},
        };

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            const litryn_u64 before = litryn_editor_session_state(s).revision;
            litryn_editor_command set = {.sequence = ++sequence,
                                         .revision = before,
                                         .kind = cases[i].kind,
                                         .furniture_field = cases[i].field,
                                         .frame_columns = cases[i].level,
                                         .text = cases[i].value,
                                         .length = strlen(cases[i].value)};
            set.style = cases[i].owner;
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            size_t size = 0;
            const unsigned char *now = litryn_editor_session_bytes(s, &size);
            char copy[2048];
            CHECK(size < sizeof(copy));
            memcpy(copy, now, size);
            copy[size] = 0;
            CHECK(strstr(copy, cases[i].written) != NULL);
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            set.length -= 1;
            CHECK(litryn_editor_session_execute(s, &set, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            litryn_editor_command undo = {.sequence = ++sequence,
                                          .revision = litryn_editor_session_state(s).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
        }

        /* A generated page is its paginate's to number; a bad format changes nothing. */
        static const struct
        {
            litryn_editor_command_kind kind;
            const char *owner;
            unsigned field, level;
            const char *value;
        } refused[] = {
            {LITRYN_EDITOR_PAGE_NUMBERING, "@body/1", 0, 0, "roman"},
            {LITRYN_EDITOR_PAGE_NUMBERING, "body", 0, 0, "{n} of"},
            {LITRYN_EDITOR_COUNTER_STYLE, "", 1, 0, "roman"},
            {LITRYN_EDITOR_COUNTER_STYLE, "", 2, 0, "{q}"},
        };

        for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
        {
            const litryn_u64 before = litryn_editor_session_state(s).revision;
            litryn_editor_command set = {.sequence = ++sequence,
                                         .revision = before,
                                         .kind = refused[i].kind,
                                         .furniture_field = refused[i].field,
                                         .frame_columns = refused[i].level,
                                         .text = refused[i].value,
                                         .length = strlen(refused[i].value)};
            set.style = refused[i].owner;
            CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == before);
        }
    }

    /* Insert before the figure: enough short paragraphs to pass one body height. */
    static char text[64 * 7];
    for (size_t i = 0; i < 64; ++i)
    {
        memcpy(text + i * 7, "Words\n\n", 7);
    }
    const char *opening = strstr(source, "Opening.");
    const litryn_editor_source_change change = {.from = (size_t)(opening - source),
                                                .to = (size_t)(opening - source),
                                                .text = text,
                                                .length = sizeof(text)};
    litryn_editor_command insert = {.sequence = ++sequence,
                                    .revision = litryn_editor_session_state(s).revision,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
    CHECK(litryn_editor_session_execute(s, &insert, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    painted moved;
    CHECK(observe(s, &moved));
    /* The written page follows the page its position, after the figure, falls on. */
    CHECK(moved.figure > 0 && moved.caption == moved.figure && moved.art == moved.figure + 1 &&
          moved.pages >= moved.art + 1);

    /* Deleting the artwork leaves the written page, which the text holds. It has no id
     * (LANGUAGE §3): it is the page tree's one image, `#N` of this revision. */
    char art[24] = {0};
    const char *const art_id = art;
    {
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision,
                                               &graph) == LITRYN_OK &&
              graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        for (size_t i = 0; i < view.node_count && !art[0]; ++i)
        {
            if (view.nodes[i].kind == LITRYN_PUBLISHING_NODE_IMAGE)
            {
                snprintf(art, sizeof(art), "#%zu", i);
            }
        }
        litryn_publishing_report_destroy(&graph);
        CHECK(art[0]);
    }
    litryn_publishing_tree_request removal = {
        .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &art_id, .count = 1};
    litryn_editor_command remove = {.sequence = ++sequence,
                                    .revision = litryn_editor_session_state(s).revision,
                                    .kind = LITRYN_EDITOR_PAGE_TREE,
                                    .tree = &removal};
    CHECK(litryn_editor_session_execute(s, &remove, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    painted released;
    CHECK(observe(s, &released));
    CHECK(!released.art_found && released.figure == moved.figure && released.pages == moved.pages);

    /* Undo: the artwork returns to its page, then the text leaves. */
    litryn_editor_command undo = {.sequence = ++sequence,
                                  .revision = litryn_editor_session_state(s).revision,
                                  .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    painted restored;
    CHECK(observe(s, &restored));
    CHECK(restored.art_found && restored.art == moved.art && restored.figure == moved.figure &&
          restored.pages == moved.pages);
    undo.sequence = ++sequence;
    undo.revision = litryn_editor_session_state(s).revision;
    CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length == strlen(source) && !memcmp(bytes, source, length));
    CHECK(observe(s, &restored));
    CHECK(restored.pages == first.pages && restored.figure == first.figure &&
          restored.art == first.art && restored.caption == first.caption);
    litryn_editor_session_destroy(s);
    return true;
}

/* The JSON of a composed document's current publication, optionally for one paragraph. */
static bool explained(const char *source, const char *wanted)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_explain(s, report.revision, report.publication, NULL, 1048576,
                                        &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const bool found = strstr(json.data, wanted) != NULL;
    if (!found)
    {
        fprintf(stderr, "wanted %s in %s\n", wanted, (const char *)json.data);
    }
    litryn_vector_destroy(&json);
    litryn_editor_session_destroy(s);
    return found;
}

/* Real composition cases: each reason is what the composer recorded for that case. */
static bool layout_explanations(void)
{
    /* An oversized body fills the region: the following paragraph opens the next one. */
    char prose[2048] = "\\page(p,width:4in,height:2in){\n"
                       "  \\frame(a,x:0in,y:0in,width:4in,height:1in)\n"
                       "  \\frame(b,x:0in,y:1in,width:4in,height:1in)\n"
                       "}\n"
                       "\\story(s,through:[a,b]){\\block(composer:line){";
    for (size_t i = 0; i < 12; ++i)
    {
        strcat(prose, "A short paragraph of text.\n\n");
    }
    strcat(prose, "End.}}\n");
    CHECK(explained(prose, "\"kind\":\"region-full\""));
    /* A story with no room and no flow says its regions ended. */
    CHECK(explained("\\page(p,width:4in,height:2in){\n"
                    "  \\frame(a,x:0in,y:0in,width:4in,height:0.2in)\n"
                    "}\n"
                    "\\story(s,through:[a]){\\block(composer:line){One.\n"
                    "\n"
                    "Two.}}\n"
                    "\n",
                    "\"reason\":\"region-ran-out\""));
    /* A declared transition is reported as itself, with its own source. */
    CHECK(explained("\\style(ch,break-before:page)\n"
                    "\\paginate(body){One.\n"
                    "\n"
                    "\\block(ch){Two.}}\n",
                    "\"reason\":\"next-page\""));
    /* A list item's, which its marker took to stand with it, is the item's, at its own text. */
    CHECK(explained("\\style(ch,break-before:page)\n"
                    "\\paginate(body){One.\n"
                    "\n"
                    "\\list(kind: numbered){\\item{\\block(ch){Two.}}}}\n",
                    "\"reason\":\"next-page\""));
    /* A keep group that cannot end its region together moves as a whole. */
    static const char keep[] = "\\style(k,keep-with-next:1)\n"
                               "\\page(p,width:4in,height:3in){\n"
                               "  \\frame(a,x:0in,y:0in,width:4in,height:0.6in)\n"
                               "  \\frame(b,x:0in,y:1in,width:4in,height:2in)\n"
                               "}\n"
                               "\\story(t,through:[a,b]){\\block(composer:line){First.\n"
                               "\n"
                               "\\block(k){Kept.}\n"
                               "\n"
                               "Next.}}\n"
                               "\n"
                               "\n";
    CHECK(explained(keep, "\"reason\":\"keep-with-next\""));
    return true;
}

/* The four style states are distinct through the query: inherited, an explicit value equal
 * to its parent, a disabling value and a reset to inheritance. */
static bool style_states(void)
{
    typedef struct
    {
        const char *body;
        litryn_composition_scope scope;
        bool value;
    } state_case;

    const state_case cases[] = {
        /* Inherits the document's auto. */
        {"\\block{One.}", LITRYN_COMPOSITION_DOCUMENT_SCOPE, true},
        /* Equal to the parent, but it is this scope's own deliberate record. */
        {"\\block(hyphenate:true){One.}", LITRYN_COMPOSITION_LOCAL_SCOPE, true},
        /* Disables locally: same supplier scope, different value. */
        {"\\block(hyphenate:false){One.}", LITRYN_COMPOSITION_LOCAL_SCOPE, false},
        /* An emptied local record is a reset: the document supplies it again. */
        {"\\block(align:start){One.}", LITRYN_COMPOSITION_DOCUMENT_SCOPE, true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source),
                       "\\style(basic,hyphenate:true)\n\\document(style:basic)\n" IN_STORY("%s"),
                       cases[i].body) > 0);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        CHECK(litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK && geometry.count);
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(snap.interaction, geometry.identity, 0, &stop) ==
              LITRYN_OK);
        const litryn_live_edit_target target = {snap.epoch,
                                                snap.generation,
                                                snap.revision,
                                                snap.attempt,
                                                snap.publication,
                                                geometry.identity.evaluation,
                                                geometry.identity.resources,
                                                stop.target,
                                                0,
                                                0};
        litryn_editor_composition_state state;
        CHECK(litryn_editor_session_paragraph_settings(s, target, &state) == LITRYN_OK);
        CHECK(state.scopes[LITRYN_COMPOSITION_HYPHENATION] == cases[i].scope);
        CHECK(state.spec.hyphenation == cases[i].value);
        litryn_editor_session_destroy(s);
    }
    return true;
}

/* The first page of `source` as painted (proof SVG), into `out`, while the session `*s` lives. */
static bool first_page(const char *source, test_allocator_state *memory, litryn_editor_session **s,
                       litryn_vector *out)
{
    litryn_live_report report;
    CHECK(compose(source, memory, s, &report) == LITRYN_OK);
    if (report.status != LITRYN_OK)
    {
        fprintf(stderr, "refused, status %d: %s\n", (int)report.status, source);
    }
    CHECK(report.status == LITRYN_OK);
    CHECK(litryn_editor_session_proof(*s, report.revision, report.publication, false, 0, SIZE_MAX,
                                      false, out) == LITRYN_OK);
    return true;
}

/* Two sources paint the same first page. */
static bool same_page(const char *a, const char *b)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL, *t = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(first_page(a, &memory, &s, &x) && first_page(b, &memory, &t, &y));
    const bool same = x.length == y.length && !memcmp(x.data, y.data, x.length);
    if (!same)
    {
        fprintf(stderr, "pages differ:\n%s\n%s\n", a, b);
    }
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(s);
    litryn_editor_session_destroy(t);
    return same;
}

/* Hyphenation's word rules and the document's exceptions (LANGUAGE §6). Unset, a rule is the
 * patterns' own (en-us: two letters before a hyphen, three after, capitals hyphenated); each
 * written at that value paints the same page. */
#define HYPHENATED(document, rules) \
    "\\style(basic, align: justify, hyphenate: true" rules ")\n" \
    "\\document(style: basic" document ")\n" \
    "\\paginate(main, width: 2.6in, height: 6in, margin: 0.5in){Typography begins with the " \
    "rhythm of ordinary prose. The same words can form an uneven edge or a carefully justified " \
    "column, and Copenhagen editors remember Constantinople fondly. Narrow measures make the " \
    "differences between hyphenation policies easy to inspect.}\n"

static bool different_page(const char *a, const char *b)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL, *t = NULL;
    litryn_vector x = {0}, y = {0};
    CHECK(first_page(a, &memory, &s, &x) && first_page(b, &memory, &t, &y));
    const bool different = x.length != y.length || memcmp(x.data, y.data, x.length);
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    litryn_editor_session_destroy(s);
    litryn_editor_session_destroy(t);
    return different;
}

/* `paint` is on `source`'s first page this many times. */
static bool painted_times(const char *source, const char *paint, size_t times)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_vector page = {0};
    CHECK(first_page(source, &memory, &s, &page));
    const char *const bytes = page.data;
    const size_t n = strlen(paint);
    size_t found = 0;
    for (size_t i = 0; i + n <= page.length; ++i)
    {
        found += !memcmp(bytes + i, paint, n);
    }
    if (found != times)
    {
        fprintf(stderr, "%s painted %zu times, not %zu: %s\n", paint, found, times, source);
    }
    litryn_vector_destroy(&page);
    litryn_editor_session_destroy(s);
    return found == times;
}

static bool hyphenation_rules(void)
{
    /* The rules written at their defaults (LANGUAGE "Hyphenation rules": en-us's 2 and 3, one
     * letter, capitals, three lines in a row, no zone) set what their absence does. */
    CHECK(same_page(HYPHENATED("", ""),
                    HYPHENATED("", ", hyphenate-before: 2, hyphenate-after: 3, "
                                   "hyphenate-min-word: 1, hyphenate-capitalized: true, "
                                   "hyphenate-limit: 3, hyphenate-zone: 0pt")));
    /* Each rule moves the breaks of this text: Constantino-ple, care-fully, Copen-hagen. */
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-capitalized: false")));
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-after: 5")));
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-before: 4")));
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-min-word: 9")));
    /* A block's own rule is its paragraphs' as its style's is. */
    CHECK(same_page(HYPHENATED("", ", hyphenate-after: 5"),
                    "\\style(basic, align: justify, hyphenate: true)\n"
                    "\\document(style: basic)\n"
                    "\\paginate(main, width: 2.6in, height: 6in, margin: 0.5in){"
                    "\\block(hyphenate-after: 5){Typography begins with the rhythm of ordinary "
                    "prose. The same words can form an uneven edge or a carefully justified "
                    "column, and Copenhagen editors remember Constantinople fondly. Narrow "
                    "measures make the differences between hyphenation policies easy to "
                    "inspect.}}\n"));
    /* Exceptions break a word only at its hyphens, case aside; another language's, and words of
     * a language without patterns, change nothing. */
    CHECK(different_page(
        HYPHENATED("", ""),
        HYPHENATED(", hyphenate-exceptions: (en-us: [\"con-stan-ti-no-ple\", \"Hyphenation\"])",
                   "")));
    CHECK(same_page(HYPHENATED("", ""),
                    HYPHENATED(", hyphenate-exceptions: (en-gb: [\"con-stan-ti-no-ple\"], "
                               "da: [\"con-stan-ti-no-ple\"])",
                               "")));
    CHECK(same_page(
        HYPHENATED(", hyphenate-exceptions: (en-us: [\"Con-stan-ti-no-ple\"])", ""),
        HYPHENATED(", hyphenate-exceptions: (en-us: [\"con-stan-ti-no-ple\", \"Con-stantinople\"])",
                   "")));
    CHECK(refused_with(HYPHENATED("", ", hyphenate-before: 17"), 3261, "17"));
    CHECK(refused_with(HYPHENATED("", ", hyphenate-min-word: 0"), 3261, "0)"));
    CHECK(refused_with(HYPHENATED("", ", hyphenate-capitalized: 1"), 3261, "1)"));
    /* At the default three this text's lines end in hyphens two in a row at most: a limit of
     * one moves it, two changes nothing. With no limit (0) it ends four in a row (mea-, differ-,
     * hyphen-, in-), which three bars. A negative count is refused. */
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-limit: 1")));
    CHECK(same_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-limit: 2")));
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-limit: 0")));
    CHECK(refused_with(HYPHENATED("", ", hyphenate-limit: -1"), 3261, "-1)"));
    /* Any count (LANGUAGE "Limits"): one longer than the paragraph's run bars nothing more. */
    CHECK(
        same_page(HYPHENATED("", ", hyphenate-limit: 0"), HYPHENATED("", ", hyphenate-limit: 40")));
    CHECK(same_page(HYPHENATED("", ", hyphenate-limit: 0"),
                    HYPHENATED("", ", hyphenate-limit: 99999999999")));
    /* A zone keeps an automatic hyphen off a line that would leave that little or less empty
     * ended before the hyphen's word; an em zone is of the paragraph's own font size. A zone of
     * a hundredth of a point changes nothing here. */
    CHECK(different_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-zone: 0.5in")));
    CHECK(same_page(HYPHENATED("", ""), HYPHENATED("", ", hyphenate-zone: 0.01pt")));
    CHECK(same_page(HYPHENATED("", ", font-size: 10pt, hyphenate-zone: 4em"),
                    HYPHENATED("", ", font-size: 10pt, hyphenate-zone: 40pt")));
    CHECK(different_page(HYPHENATED("", ", font-size: 10pt"),
                         HYPHENATED("", ", font-size: 10pt, hyphenate-zone: 4em")));
    CHECK(refused_with(HYPHENATED("", ", hyphenate-zone: -1pt"), 3261, "-1pt"));
    CHECK(refused_with(HYPHENATED("", ", hyphenate-zone: 2"), 3261, "2)"));
    CHECK(refused_with(HYPHENATED(", hyphenate-exceptions: (en-us: [\"-tide\"])", ""), 3260,
                       "\"-tide\""));
    CHECK(refused_with(HYPHENATED(", hyphenate-exceptions: (en-us: [\"ti--de\"])", ""), 3260,
                       "\"ti--de\""));
    CHECK(refused_with(HYPHENATED(", hyphenate-exceptions: (en-us: [\"ti-de\", \"ti-de\"])", ""),
                       3260, "\"ti-de\"]"));
    /* One word alone is the list of it (LANGUAGE "Values"), refused as that word would be. */
    CHECK(refused_with(HYPHENATED(", hyphenate-exceptions: (en-us: \"-tide\")", ""), 3260,
                       "\"-tide\")"));
    CHECK(same_page(HYPHENATED(", hyphenate-exceptions: (en-us: \"tide-way\")", ""),
                    HYPHENATED(", hyphenate-exceptions: (en-us: [\"tide-way\"])", "")));
    CHECK(refused_with(HYPHENATED(", hyphenate-exceptions: [\"tide\"]", ""), 3260, "[\"tide\"]"));
    /* Alignment (LANGUAGE §6): `justify` sets the last line at the start; `center-justify`
     * centres it, `end-justify` sets it at the end; `full-justify` justifies it too. */
    CHECK(different_page(HYPHENATED("", ""),
                         "\\style(basic, align: center-justify, hyphenate: true)\n"
                         "\\document(style: basic)\n"
                         "\\paginate(main, width: 2.6in, height: 6in, margin: 0.5in){Typography "
                         "begins with the rhythm of ordinary prose. The same words can form an "
                         "uneven edge or a carefully justified column, and Copenhagen editors "
                         "remember Constantinople fondly. Narrow measures make the differences "
                         "between hyphenation policies easy to inspect.}\n"));
    CHECK(different_page(HYPHENATED("", ""),
                         "\\style(basic, align: full-justify, hyphenate: true)\n"
                         "\\document(style: basic)\n"
                         "\\paginate(main, width: 2.6in, height: 6in, margin: 0.5in){Typography "
                         "begins with the rhythm of ordinary prose. The same words can form an "
                         "uneven edge or a carefully justified column, and Copenhagen editors "
                         "remember Constantinople fondly. Narrow measures make the differences "
                         "between hyphenation policies easy to inspect.}\n"));
    /* `end-justify` sets the last line at the end: neither at the start nor centred. */
#define END_JUSTIFIED(align) \
    "\\style(basic, align: " align ", hyphenate: true)\n\\document(style: basic)\n" \
    "\\paginate(main, width: 2.6in, height: 6in, margin: 0.5in){Typography begins with " \
    "the rhythm of ordinary prose. The same words can form an uneven edge or a carefully " \
    "justified column.}\n"
    CHECK(different_page(END_JUSTIFIED("justify"), END_JUSTIFIED("end-justify")));
    CHECK(different_page(END_JUSTIFIED("center-justify"), END_JUSTIFIED("end-justify")));
#undef END_JUSTIFIED
    /* Refused at the composition value, as any other unknown word there. */
    CHECK(
        refuses("\\style(basic, align: justify-all)\n\\document(style: basic)\n" IN_STORY("A\n")));
    puts("PASS hyphenation: word rules and exceptions; justify, center-justify, end-justify and "
         "full-justify");
    return true;
}

#undef HYPHENATED

/* Keeps (LANGUAGE §6): `keep-with-next: <lines>` keeps a paragraph's last line with the next
 * one's first lines, all of them when it has fewer. Frame a holds three lines: "First.", "Kept."
 * and the first line of the paragraph after, so one line kept fits and two move "Kept." on; with
 * no orphans asked, which would move that line on alone. */
#define KEPT(keep, after) \
    "\\style(k, keep-with-next: " keep ")\n" \
    "\\page(p, width: 2in, height: 3in){\n" \
    "  \\frame(a, x: 0in, y: 0in, width: 2in, height: 0.75in, inset: 0in)\n" \
    "  \\frame(b, x: 0in, y: 1in, width: 2in, height: 2in, inset: 0in)\n" \
    "}\n" \
    "\\story(t, through: [a, b]){\\block(composer: line, leading: 12pt, font-size: 10pt, " \
    "orphans: 0, widows: 0){" \
    "First.\n\n\\block(k){Kept.}\n\n" after "}}\n"
#define LONG "The next paragraph runs over several lines of this narrow frame."
#define PAGED(keep) \
    "\\style(k, keep-with-next: " keep ")\n" \
    "\\paginate(m, width: 2in, height: 1.75in, margin: 0.5in){" \
    "\\block(composer: line, leading: 12pt, font-size: 10pt, orphans: 0, widows: " \
    "0){First.\n\n\\block(k){Kept.}" \
    "\n\n" LONG "}}\n"

/* Relative leading and indents (LANGUAGE §6): an em resolves against each paragraph's own font
 * size and inherits as written, so `leading: 1.4em` on the document's 10pt style sets a 24pt
 * block at 33.6pt; each page equals the one with the absolute lengths written. */
#define RELATIVE(leading, heading, start, first, end) \
    "\\style(basic, font-family: \"Tinos\", font-size: 10pt, leading: " leading ")\n" \
    "\\document(style: basic)\n" \
    "\\style(h, font-size: 24pt" heading ")\n" \
    "\\paginate(m, width: 3in, height: 4in, margin: 0.5in){\\block(h){Heading words that " \
    "wrap over lines}\n\n\\block(start-indent: " start ", first-indent: " first \
    ", end-indent: " end "){Body text that runs over several lines of the page so that the " \
    "indents show clearly here.}\n\n\\list{\\item{One item of a list that wraps over its " \
    "lines.}}}\n"

static bool relative_lengths(void)
{
    CHECK(same_page(RELATIVE("1.4em", "", "2em", "1em", "1.5em"),
                    RELATIVE("14pt", ", leading: 33.6pt", "20pt", "10pt", "15pt")));
    CHECK(same_page(RELATIVE("1.4em", "", "2em", "-1em", "0em"),
                    RELATIVE("14pt", ", leading: 33.6pt", "20pt", "-10pt", "0pt")));
    CHECK(same_page(RELATIVE("1em + 4pt", "", "1em + 10pt", "0pt", "0pt"),
                    RELATIVE("14pt", ", leading: 28pt", "20pt", "0pt", "0pt")));
    CHECK(different_page(RELATIVE("1.4em", "", "2em", "1em", "1.5em"),
                         RELATIVE("1.4em", ", leading: 14pt", "2em", "1em", "1.5em")));
    /* A list item's indent in em, of the item's own font size. */
    CHECK(same_page("\\style(basic, font-family: \"Tinos\", font-size: 10pt)\n"
                    "\\document(style: basic)\n"
                    "\\style(for: \\list, start-indent: 3em)\n"
                    "\\paginate(m, width: 3in, height: 4in, margin: 0.5in){\\list{\\item{One item "
                    "of a list that wraps over its lines.}}}\n",
                    "\\style(basic, font-family: \"Tinos\", font-size: 10pt)\n"
                    "\\document(style: basic)\n"
                    "\\style(for: \\list, start-indent: 30pt)\n"
                    "\\paginate(m, width: 3in, height: 4in, margin: 0.5in){\\list{\\item{One item "
                    "of a list that wraps over its lines.}}}\n"));
    /* A nested item adds its enclosing item's indent, each em of its own item's font size: 2em
     * at 10pt and 2em at 20pt are 20pt and 40pt, not 4em at 20pt. */
#define NESTED(OUTER, INNER) \
    "\\style(basic, font-family: \"Tinos\", font-size: 10pt)\n\\document(style: basic)\n" \
    "\\style(outer, start-indent: " OUTER ")\n" \
    "\\style(inner, start-indent: " INNER ", font-size: 20pt)\n" \
    "\\paginate(m, width: 6in, height: 4in, margin: 0.5in){\n" \
    "\\list(style: outer){\\item{Outer\n\\list(style: inner){\\item{Inner}}}}\n}\n"
    CHECK(same_page(NESTED("2em", "2em"), NESTED("20pt", "40pt")));
    CHECK(different_page(NESTED("2em", "2em"), NESTED("20pt", "80pt")));
#undef NESTED
    /* Leading is positive; start and end indents never negative; a first indent's parts take one
     * sign and never hang past the start edge. */
    CHECK(refuses(RELATIVE("0em", "", "0pt", "0pt", "0pt")));
    CHECK(refuses(RELATIVE("-1em", "", "0pt", "0pt", "0pt")));
    CHECK(refuses(RELATIVE("1.4em", "", "-1em", "0pt", "0pt")));
    CHECK(refuses(RELATIVE("1.4em", "", "0pt", "0pt", "-1em")));
    CHECK(refuses(RELATIVE("1.4em", "", "2em", "-1em + 2pt", "0pt")));
    CHECK(refuses(RELATIVE("1.4em", "", "1em", "-2em", "0pt")));
    /* A start indent and a first indent of different units are decided at the paragraph's size. */
    CHECK(refused_with(RELATIVE("1.4em", "", "10pt", "-20pt", "0pt"), 3302, "\\block(start"));
    CHECK(refused_with(RELATIVE("1.4em", "", "10pt", "-2em", "0pt"), 3302, "\\block(start"));
    CHECK(same_page(RELATIVE("1.4em", "", "10pt", "-1em", "0pt"),
                    RELATIVE("1.4em", "", "10pt", "-10pt", "0pt")));
    /* An empty paginate under a relative leading composes. */
    CHECK(composes("\\style(basic, font-family: \"Tinos\", leading: 1.4em)\n"
                   "\\document(style: basic)\n\\paginate(m, width: 3in, height: 4in){}\n"));
    puts("PASS relative lengths: leading and indents in em, of each paragraph's font size");
    return true;
}

#undef RELATIVE

/* `keep-together`: the paragraph after "First." moves whole to frame b; on generated pages a
 * paragraph longer than a page opens the next page and breaks there, as any paragraph does. */
#define TOGETHER(flag, text) \
    "\\style(t, keep-together: " flag ")\n" \
    "\\page(p, width: 2in, height: 3in){\n" \
    "  \\frame(a, x: 0in, y: 0in, width: 2in, height: 0.75in, inset: 0in)\n" \
    "  \\frame(b, x: 0in, y: 1in, width: 2in, height: 2in, inset: 0in)\n" \
    "}\n" \
    "\\story(t, through: [a, b]){\\block(composer: line, leading: 12pt, font-size: 10pt, " \
    "orphans: 0, widows: 0){" \
    "First.\n\n\\block(t){" text "}}}\n"
#define TOGETHER_PAGED(flag, text) \
    "\\style(t, keep-together: " flag ")\n" \
    "\\paginate(m, width: 2in, height: 1.75in, margin: 0.5in){" \
    "\\block(composer: line, leading: 12pt, font-size: 10pt, orphans: 0, widows: " \
    "0){First.\n\n\\block(t){" text "}}}\n"
#define LONGER LONG " It goes on."
#define MANY LONG " " LONG " " LONG

/* What no column has room for is told where it is written and marked where it stands (3091),
 * whatever stands there: text, a list's in a cell too, what a command generates, an empty line, a
 * body that holds nothing. */
static bool roomless(void)
{
#define LOW(text) "\\paginate(m, width: 3in, height: 1in, margin: 0.2in){First.\n\n" text "}\n"
#define HIGH "\\format(font-size: 60pt){High}"
    CHECK(refused_on(LOW(HIGH), 3091, "High", 1));
    CHECK(refused_on(LOW("\\blankline\n\n" HIGH), 3091, "High", 1));
    CHECK(refused_on(LOW("\\list{\\item{" HIGH "}}"), 3091, "High", 1));
    CHECK(
        refused_on(LOW("\\table{\\row{\\cell{\\list{\\item{" HIGH "}}} | two}}"), 3091, "High", 1));
    CHECK(refused_on(LOW("\\block(font-size: 60pt){\\page-number}"), 3091, "\\page-number", 1));
    CHECK(refused_on(LOW("\\table{\\row{\\cell(font-size: 60pt){\\page-number} | two}}"), 3091,
                     "\\page-number", 1));
    CHECK(refused_on(LOW("\\block(font-size: 60pt){\\blankline}"), 3091, "\\blankline", 1));
    CHECK(refused_on(LOW("\\table{\\row{\\cell(inset: 0.4in){} | two}}"), 3091, "{} |", 1));
#undef HIGH
#undef LOW
    puts("PASS what no column has room for: told where it is written, marked where it stands");
    return true;
}

static bool keeps(void)
{
    /* Zero keeps nothing: the page is the one without the style's keep. */
    CHECK(same_page(KEPT("0", LONG), KEPT("0", LONG)));
    CHECK(same_page(KEPT("1", LONG), KEPT("0", LONG)));
    CHECK(different_page(KEPT("2", LONG), KEPT("1", LONG)));
    CHECK(same_page(KEPT("2", LONG), KEPT("8", LONG)));
    CHECK(explained(KEPT("2", LONG), "\"reason\":\"keep-with-next\""));
    /* A next paragraph of one line is all the lines a larger count keeps. */
    CHECK(same_page(KEPT("3", "Short."), KEPT("1", "Short.")));
    /* Generated pages place it the same way, and their check of the placed lines agrees. */
    CHECK(same_page(PAGED("1"), PAGED("0")));
    CHECK(different_page(PAGED("2"), PAGED("1")));
    /* More lines than any page holds with it: it stands as if it kept none, a problem there. */
    CHECK(refused_with(PAGED("8"), 3091, "Kept."));
    /* A line count, any whole number; a Boolean is a value of another kind. */
    CHECK(refuses(KEPT("1.5", LONG)));
    CHECK(same_page(KEPT("12", LONG), KEPT("8", LONG)));
    CHECK(refuses(KEPT("true", LONG)));
    CHECK(refuses(KEPT("1pt", LONG)));
    CHECK(different_page(TOGETHER("true", LONGER), TOGETHER("false", LONGER)));
    CHECK(explained(TOGETHER("true", LONGER), "\"reason\":\"keep-together\""));
    /* A paragraph that fits where it stands is not moved. */
    CHECK(same_page(TOGETHER("true", "Short."), TOGETHER("false", "Short.")));
    CHECK(same_page(TOGETHER_PAGED("true", "Short."), TOGETHER_PAGED("false", "Short.")));
    CHECK(different_page(TOGETHER_PAGED("true", LONGER), TOGETHER_PAGED("false", LONGER)));
    /* Longer than any column: it opens the next column and breaks there, never overset. */
    CHECK(composes(TOGETHER_PAGED("true", MANY)));
    CHECK(different_page(TOGETHER_PAGED("true", MANY), TOGETHER_PAGED("false", MANY)));
    CHECK(refuses(TOGETHER("1", LONG)));
    puts("PASS keeps: keep-with-next as a line count, keep-together");
    return true;
}

#undef KEPT
#undef PAGED
#undef TOGETHER
#undef TOGETHER_PAGED
#undef MANY
#undef LONGER
#undef LONG

/* One cascade (LANGUAGE §6): a style sets properties only (3167); declarations share one
 * namespace (3168); an element's own property options come before its own style and every
 * `for:` style, an item's before its list's, a list's `style:` styles and numbers its items, a
 * block's own paragraph properties come before its style's; ordinary spaces beside a fixed space
 * merge into it (§8). */
static bool style_cascade(void)
{
    CHECK(refused_with("\\style(s, level: 2)\n" IN_STORY("A\n"), 3167, "level"));
    CHECK(refused_with("\\style(s, kind: numbered)\n" IN_STORY("A\n"), 3167, "kind"));
    CHECK(refused_with("\\style(s, italic: true, start: 2)\n" IN_STORY("A\n"), 3167, "start"));
    CHECK(refused_with("\\style(s, x: 1in)\n" IN_STORY("A\n"), 3167, "x: 1in"));
    CHECK(refused_with("\\let(s: 2mm)\n\\style(s, italic: true)\n" IN_STORY("A\n"), 3168,
                       "\\style(s"));
    CHECK(refused_with(
        "\\style(n, italic: true)\n\\command(n){ return doc.text('n') }\n" IN_STORY("A\n"), 3168,
        "\\command(n"));
    CHECK(refused_with("\\artwork(a){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
                       "\\style(a, italic: true)\n" IN_STORY("A\n"),
                       3168, "\\style(a"));
    /* A heading's own options paint as the same properties through its own style, and come
     * before its `for:` styles. */
    CHECK(same_page(
        "\\style(h, font-size: 20pt, align: center, leading: 30pt, italic: true)\n"
        "\\style(for: \\heading, font-size: 30pt, color: (r: 200, g: 0, b: 0))\n" IN_STORY(
            "\\heading(level: 2, style: h){Title}\n\nText.\n"),
        "\\style(for: \\heading, font-size: 30pt, color: (r: 200, g: 0, b: 0))\n" IN_STORY(
            "\\heading(level: 2, font-size: 20pt, align: center, leading: "
            "30pt, italic: true){Title}\n\nText.\n")));
    /* A list's style numbers and styles its items; an item's own options come before its
     * list's. */
    CHECK(same_page("\\style(s, font-size: 14pt, numbering: \"({n})\")\n" IN_STORY(
                        "\\list(kind: numbered, style: s){\\item{One}\\item{Two}}\n"),
                    IN_STORY("\\list(kind: numbered, numbering: \"({n})\"){\\item(font-size: "
                             "14pt){One}\\item(font-size: 14pt){Two}}\n")));
    /* An empty numbering format decodes to no bytes, which has no storage: refused, in a style
     * as in a counter style. */
    CHECK(refuses("\\style(s, numbering: \"\")\n" IN_STORY(
        "\\list(kind: numbered, style: s){\\item{One}\\item{Two}}\n")));
    CHECK(refuses("\\style(for: \\heading(level: 1), numbering: \"\")\n" IN_STORY(
        "\\heading(level: 1){A}\n")));
    CHECK(same_page(IN_STORY("\\list(font-size: 20pt){\\item(font-size: 10pt){One}}\n"),
                    IN_STORY("\\list{\\item(font-size: 10pt){One}}\n")));
    CHECK(same_page("\\style(s, font-size: 20pt)\n" IN_STORY(
                        "\\list(style: s){\\item(font-size: 10pt){One}}\n"),
                    IN_STORY("\\list{\\item(font-size: 10pt){One}}\n")));
    /* A block's own paragraph properties, as its style's. */
    CHECK(same_page(IN_STORY("\\block(start-indent: 12mm, leading: 18pt){A long enough line "
                             "of text to wrap onto a second line in the column here.}\n"),
                    "\\style(b, start-indent: 12mm, leading: 18pt)\n" IN_STORY(
                        "\\block(b){A long enough line of text to wrap onto a second line in "
                        "the column here.}\n")));
    /* A heading's composition from its style alone. */
    CHECK(same_page("\\style(h, align: center)\n" IN_STORY("\\heading(style: h){Title}\n"),
                    IN_STORY("\\heading(align: center){Title}\n")));
    CHECK(same_page(IN_STORY("12\\space(thin) 500 and 7 \\space(em) 8.\n"),
                    IN_STORY("12\\space(thin)500 and 7\\space(em)8.\n")));
    /* Text properties only on an inline element; a repeated own option is ambiguous. */
    CHECK(problem_at(IN_STORY("\\link(\"https://a.b\", leading: 2pt){a}\n"), "leading"));
    CHECK(composes(
        IN_STORY("\\link(\"https://a.b\", font-size: 14pt){a} \\verb(italic: true){b}\n")));
    CHECK(refuses(IN_STORY("\\heading(font-size: 20pt, font-size: 10pt){T}\n")));
    CHECK(refuses(IN_STORY("\\list(style: none-such){\\item{a}}\n")));
    puts("PASS one cascade: option classes, one namespace, own options and list styles");
    return true;
}

#define KINDS \
    "\\artwork(a){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:(r:0,g:0,b:0))}\n" \
    "\\style(for: \\heading(level: 1), numbering: arabic)\n" \
    "\\style(for: \\heading(level: 2), numbering: arabic, reset-at: none)\n" \
    "\\style(for: \\figure(kind: plate), numbering: \"Plate {n:I}\")\n" \
    "\\style(for: \\figure, reset-at: \\heading(level: 1))\n" IN_STORY( \
        "\\heading{One}\n\n\\heading(h2a, level: 2){A}\n\n" \
        "\\figure(p1, kind: plate){" PICTURE "\\caption{P1}}\n\n" \
        "\\figure(f1){" PICTURE "\\caption{F1}}\n\n\\heading{Two}\n\n" \
        "\\heading(h2b, level: 2){B}\n\n\\figure(p2, kind: plate){" PICTURE "\\caption{P2}}\n\n" \
        "\\figure(f2){" PICTURE "\\caption{F2}}\n")
#define PICTURE "\\group(width:1in,height:0.5in){\\a}"

/* Counters (LANGUAGE §8): each figure kind counts apart, labelled by its name or its style,
 * `reset-at: \\heading(level: k)` restarts one at those headings (a `for: \\figure` style every
 * kind's) and `none` never; `page` and anything else are problem 3171. */
static bool counters(void)
{
    static const struct
    {
        const char *label, *number, *title;
    } want[] = {{"h2a", "1.1", "A"},      {"h2b", "2.2", "B"},     {"p1", "Plate I", "P1"},
                {"f1", "Figure 1", "F1"}, {"p2", "Plate I", "P2"}, {"f2", "Figure 1", "F2"}};

    for (size_t i = 0; i < sizeof(want) / sizeof(*want); ++i)
    {
        CHECK(semantics(KINDS, 12, 0, want[i].label, want[i].number, want[i].title));
    }
    CHECK(refused_with("\\style(s, reset-at: page)\n" IN_STORY("A\n"), 3171, "page)"));
    CHECK(refused_with("\\style(s, reset-at: \\heading(level: 9))\n" IN_STORY("A\n"), 3171,
                       "\\heading(level: 9)"));
    CHECK(composes("\\style(for: \\figure(kind: figure), numbering: roman)\n" IN_STORY("A\n")));
    /* A figure's `style:` (LANGUAGE §6): its counter options before the `for:` styles, its
     * wrap ignored in text; its kind's counter shared with the unstyled figures. */
#define STYLED_FIGURES(style) \
    "\\artwork(a){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:(r:0,g:0,b:0))}\n" \
    "\\style(look, base: plate-look, wrap: bounds)\n" \
    "\\style(plate-look, numbering: \"Plate {n:I}\")\n" \
    "\\style(for: \\figure, numbering: \"Fig. {n}\")\n" IN_STORY( \
        "\\figure(s1, style: " style "){" PICTURE "\\caption{S1}}\n\n" \
        "\\figure(s2){" PICTURE "\\caption{S2}}\n")
    CHECK(semantics(STYLED_FIGURES("look"), 4, 0, "s1", "Plate I", "S1"));
    CHECK(semantics(STYLED_FIGURES("look"), 4, 0, "s2", "Fig. 2", "S2"));
    CHECK(composes(STYLED_FIGURES("look")));
    CHECK(problem_at(STYLED_FIGURES("nosuch"), "nosuch"));
#undef STYLED_FIGURES
    /* A list of one kind's figures, each with its page. */
    CHECK(composes(KINDS "\\paginate(q){\\contents(\\figure(kind: plate), page-numbers: true)\n\n"
                         "\\contents(\\figure)}\n"));
    CHECK(refuses(KINDS "\\paginate(q){\\contents(\\figure(kind: plate), depth: 2)}\n"));
    /* A bulleted list's marker and the gap after it (LANGUAGE §6), its own or its styles'. */
    CHECK(same_page("\\style(for: \\list, marker: \"\xE2\x80\x93\", marker-gap: 2mm)\n" IN_STORY(
                        "\\list{\\item{One}\\item{Two}}\n"),
                    IN_STORY("\\list(marker: \"\xE2\x80\x93\", marker-gap: 2mm){\\item{One}"
                             "\\item{Two}}\n")));
    CHECK(refused_with("\\style(for: \\list, marker: \"\")\n" IN_STORY("A\n"), 3172, "\"\")"));
    CHECK(refused_with("\\style(for: \\list, marker-gap: -1pt)\n" IN_STORY("A\n"), 3172, "-1pt"));
    CHECK(
        refused_with("\\style(for: \\list, marker-gap: -0.5em)\n" IN_STORY("A\n"), 3172, "-0.5em"));
    /* A gap in em is of the item's own font size: 0.5em at 20pt is 10pt. */
    CHECK(same_page("\\style(for: \\list, font-size: 20pt, marker-gap: 0.5em)\n" IN_STORY(
                        "\\list{\\item{One}\\item{Two}}\n"),
                    "\\style(for: \\list, font-size: 20pt, marker-gap: 10pt)\n" IN_STORY(
                        "\\list{\\item{One}\\item{Two}}\n")));
    CHECK(different_page("\\style(for: \\list, font-size: 20pt, marker-gap: 0.5em)\n" IN_STORY(
                             "\\list{\\item{One}\\item{Two}}\n"),
                         "\\style(for: \\list, font-size: 20pt, marker-gap: 6pt)\n" IN_STORY(
                             "\\list{\\item{One}\\item{Two}}\n")));
    puts("PASS counters: figure kinds, a figure's style, reset-at, lists of figures, markers");
    return true;
}

#undef PICTURE
#undef KINDS

#define CARD(body) "\\page(p,width:4in,height:4in){\n" body "}\n"
#define BOXED "fill:(r:200,g:220,b:240),stroke:(paint:(r:0,g:0,b:128),width:2pt),corner:4pt"

/* Object styles (LANGUAGE §6): a frame's, a drawn shape's or a group's style gives what the
 * object does not write, through its `base:` chain and then `for:` styles of its command; two
 * unrelated `for:` styles setting one property are problem 3169 at the object. */
static bool object_styles(void)
{
    CHECK(same_page(
        "\\style(boxed," BOXED
        ",inset:6pt)\n" CARD("\\rectangle(x:1in,y:1in,width:1in,height:1in,style:boxed)\n"
                             "\\frame(f,x:0.5in,y:2.5in,width:3in,height:1in,style:boxed){Text}\n"),
        CARD("\\rectangle(x:1in,y:1in,width:1in,height:1in," BOXED ")\n"
             "\\frame(f,x:0.5in,y:2.5in,width:3in,height:1in," BOXED ",inset:6pt){Text}\n")));
    /* Its own option first, then its style's chain, then `for:` styles. */
    CHECK(same_page("\\style(base-box,fill:(r:1,g:2,b:3),corner:2pt)\n"
                    "\\style(boxed,base:base-box,fill:(r:9,g:9,b:9))\n"
                    "\\style(for:\\rectangle,stroke:(r:0,g:0,b:0),corner:8pt)\n" CARD(
                        "\\rectangle(x:1in,y:1in,width:1in,height:1in,style:boxed,"
                        "fill:(r:200,g:0,b:0))\n"),
                    CARD("\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:200,g:0,b:0),"
                         "corner:2pt,stroke:(r:0,g:0,b:0))\n")));
    CHECK(same_page("\\style(for:\\frame,columns:2,gutter:4mm)\n" CARD(
                        "\\frame(f,x:0.5in,y:0.5in,width:3in,height:1in){Text text text text text "
                        "text text text text text text text text text text text text.}\n"),
                    CARD("\\frame(f,x:0.5in,y:0.5in,width:3in,height:1in,columns:2,gutter:4mm){"
                         "Text text text text text text text text text text text text text text "
                         "text text text.}\n")));
    CHECK(same_page("\\style(lifted,opacity:80%,blend:multiply)\n" CARD(
                        "\\group(style:lifted){\\rectangle(x:1in,y:1in,width:1in,height:1in,"
                        "fill:(r:0,g:0,b:0))}\n"),
                    CARD("\\group(opacity:80%,blend:multiply){\\rectangle(x:1in,y:1in,width:1in,"
                         "height:1in,fill:(r:0,g:0,b:0))}\n")));
    CHECK(refused_with("\\style(for:\\rectangle,fill:(r:1,g:2,b:3))\n"
                       "\\style(for:\\rectangle,fill:(r:3,g:2,b:1))\n" CARD(
                           "\\rectangle(x:1in,y:1in,width:1in,height:1in)\n"),
                       3169, "\\rectangle(x:1in"));
    /* One built on the other refines it. */
    CHECK(composes("\\style(a,for:\\rectangle,fill:(r:1,g:2,b:3))\n"
                   "\\style(for:\\rectangle,base:a,fill:(r:3,g:2,b:1))\n" CARD(
                       "\\rectangle(x:1in,y:1in,width:1in,height:1in)\n")));
    CHECK(refused_with(CARD("\\rectangle(x:1in,y:1in,width:1in,height:1in,style:nope)\n"), 3170,
                       "nope"));
    /* Wrap options through styles: a named style's and a `for:` style's paint as the object's
     * own; a styled gap or side with no wrap, and a frame's styled wrap, are ignored; a styled
     * value no wrap takes is refused at the style's value. */
#define WRAPPED(style, object) \
    style CARD( \
        "\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n" object) "\\story(s,through:[a]){" \
                                                                    "Lorem ipsum dolor sit amet, " \
                                                                    "consectetur adipiscing " \
                                                                    "elit, sed do " \
                                                                    "eiusmod tempor incididunt " \
                                                                    "ut labore et dolore magna " \
                                                                    "aliqua. Ut enim ad minim " \
                                                                    "veniam.}\n"
#define SQUARE "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:0,g:0,b:0)"
    CHECK(same_page(
        WRAPPED("\\style(w,wrap:bounds,wrap-gap:6pt,wrap-side:left)\n", SQUARE ",style:w)\n"),
        WRAPPED("", SQUARE ",wrap:bounds,wrap-gap:6pt,wrap-side:left)\n")));
    CHECK(same_page(WRAPPED("\\style(for:\\group,wrap:jump)\n", "\\group{" SQUARE ")}\n"),
                    WRAPPED("", "\\group(wrap:jump){" SQUARE ")}\n")));
    CHECK(same_page(WRAPPED("\\style(for:\\rectangle,wrap:jump)\n", SQUARE ",wrap:none)\n"),
                    WRAPPED("", SQUARE ")\n")));
    CHECK(same_page(WRAPPED("\\style(w,wrap-gap:6pt,wrap-side:left)\n", SQUARE ",style:w)\n"),
                    WRAPPED("", SQUARE ")\n")));
    CHECK(!same_page(WRAPPED("", SQUARE ",wrap:jump)\n"), WRAPPED("", SQUARE ")\n")));
    CHECK(refused_with(WRAPPED("\\style(w,wrap:jump)\n",
                               "\\frame(b,x:0.5in,y:3.6in,width:3in,height:0.3in,style:w){Text}\n"),
                       3280, "w){Text}"));
    CHECK(refused_with(WRAPPED("\\style(w,wrap:sideways)\n", SQUARE ",style:w)\n"), 3119,
                       "sideways"));
    /* An image's and an artwork use's style: their wrap, a named style's and `for: \\image`;
     * a use's inputs beside its style; a style naming none refused at its name. */
#define PICTURE "\\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:1in"
#define POST "\\artwork(post,inputs:(c:(r:0,g:0,b:0))){\\rectangle(width:1in,height:1in,fill:c)}\n"
    CHECK(same_page(WRAPPED("\\style(w,wrap:bounds,wrap-gap:6pt)\n", PICTURE ",style:w)\n"),
                    WRAPPED("", PICTURE ",wrap:bounds,wrap-gap:6pt)\n")));
    CHECK(same_page(WRAPPED("\\style(for:\\image,wrap:jump)\n", PICTURE ")\n"),
                    WRAPPED("", PICTURE ",wrap:jump)\n")));
    CHECK(same_page(WRAPPED(POST "\\style(w,wrap:jump)\n", "\\post(x:1in,y:1in,style:w)\n"),
                    WRAPPED(POST, "\\post(x:1in,y:1in,wrap:jump)\n")));
    CHECK(same_page(
        WRAPPED(POST "\\style(w,wrap:jump)\n", "\\post(x:1in,y:1in,c:(r:9,g:9,b:9),style:w)\n"),
        WRAPPED(POST, "\\post(x:1in,y:1in,c:(r:9,g:9,b:9),wrap:jump)\n")));
    /* A styled wrap beside the use's own gap, with and without inputs, as its own wrap; a
     * decoration's style, read where its call is, as its own wrap. */
#define POST0 "\\artwork(post){\\rectangle(width:1in,height:1in,fill:(r:0,g:0,b:0))}\n"
    CHECK(same_page(
        WRAPPED(POST "\\style(w,wrap:bounds)\n", "\\post(x:1in,y:1in,wrap-gap:6pt,style:w)\n"),
        WRAPPED(POST, "\\post(x:1in,y:1in,wrap:bounds,wrap-gap:6pt)\n")));
    CHECK(same_page(
        WRAPPED(POST0 "\\style(w,wrap:bounds)\n", "\\post(x:1in,y:1in,wrap-gap:6pt,style:w)\n"),
        WRAPPED(POST0, "\\post(x:1in,y:1in,wrap:bounds,wrap-gap:6pt)\n")));
#define DECORATION \
    "\\artwork(d){\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:0,g:0,b:0))}\n"
    CHECK(same_page(
        WRAPPED(DECORATION "\\style(w,wrap:jump)\n\\document(decorations:[\\d(style:w)])\n", ""),
        WRAPPED(DECORATION "\\document(decorations:[\\d(wrap:jump)])\n", "")));
    CHECK(!same_page(WRAPPED(DECORATION "\\document(decorations:[\\d(wrap:jump)])\n", ""),
                     WRAPPED(DECORATION "\\document(decorations:[d])\n", "")));
#undef DECORATION
#undef POST0
    CHECK(refused_with(WRAPPED(POST, "\\post(x:1in,y:1in,style:nope)\n"), 3170, "nope"));
    CHECK(refused_with(WRAPPED("", PICTURE ",style:nope)\n"), 3170, "nope"));
    /* `for: \\table` and `for: \\row` style every table and row as `style:` styles one. */
    CHECK(same_page(
        "\\style(for:\\table,fill:(gray:80%),stroke:(paint:black,width:1pt),"
        "font-size:9pt)\n" IN_STORY("\\table{\\row{a | b}\n\\row{c | d}}"),
        "\\style(t,fill:(gray:80%),stroke:(paint:black,width:1pt),font-size:9pt)\n" IN_STORY(
            "\\table(style:t){\\row{a | b}\n\\row{c | d}}")));
    CHECK(same_page(
        "\\style(for:\\row,fill:(gray:80%))\n" IN_STORY("\\table{\\row{a | b}\n"
                                                        "\\row{c | d}}"),
        IN_STORY("\\table{\\row(fill:(gray:80%)){a | b}\n\\row(fill:(gray:80%)){c | d}}")));
#undef POST
#undef PICTURE
#undef SQUARE
#undef WRAPPED
    puts("PASS object styles: frames, drawn shapes, groups, images and artwork uses, wrap options "
         "too, and for: tables and rows");
    return true;
}

#undef BOXED
#undef CARD

/* Semantics grant no edit authority: of everything a call generates, only the input it forwards
 * has editing cells, and a figure is no position. */
static bool generated_structure_is_read_only(void)
{
    static const char source[] =
        "\\artwork(chart){\\rectangle(x:0in,y:0in,width:1in,height:1in,"
        "fill:(r:0,g:0,b:0))}\n"
        "\\command(g, takes: inline, returns: blocks){\n"
        "  return doc.content({\n"
        "    c.heading({level=1,numbering = 'arabic',id='h',body=doc.text('Made')}),\n"
        "    c.block({composer='line',body=doc.forward(body)}),\n"
        "    c.list({body={c.item({body=doc.text('Item')})}}),\n"
        "    c.figure({body={c.group({width=(1*inch),height=(1*inch),body=c.place({'chart'})}),\n"
        "                    c.caption({body=doc.text('Cap')})}}),\n"
        "  })\n"
        "}\n"
        "\\lua{c=doc\n"
        "}\n"
        "\\paginate(main){\\g{typed}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_live_snapshot snapshot;
    litryn_native_edit_view geometry;
    CHECK(litryn_editor_session_snapshot(s, &snapshot) == LITRYN_OK &&
          litryn_native_edit_get(snapshot.interaction, &geometry) == LITRYN_OK);
    /* Heading, forwarded input, marker, item, figure, caption: only line 1 edits. */
    CHECK(geometry.lines == 6 && geometry.count != 0);
    for (size_t i = 0; i < geometry.count; ++i)
    {
        CHECK(test_cell(snapshot.interaction, i).line == 1);
    }
    litryn_editor_session_destroy(s);
    puts("PASS generated structure is read-only; only a forwarded input has editing cells");
    return true;
}

/* A reference shows what it asks for, or is a problem located at it (LANGUAGE §8 "\ref"): its
 * label, the default, or its number asked of a target with none is a problem standing as `?`, never
 * the target's title in a number's place; its title or page is shown. The document composes. */
static bool unnumbered_references(void)
{
    static const char source[] =
        "\\paginate(text){\\heading(plain, level: 1){Methods}\n\n"
        "\\heading(counted, level: 1, numbering: arabic){Results}\n\n"
        "A \\ref(plain) B \\ref(plain, show: number) C \\ref(plain, show: title) D "
        "\\ref(plain, show: page) E \\ref(counted) F \\ref(counted, show: number) G "
        "\\ref(plain, show: label-title) H \\ref(counted, show: label-title).}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(report.semantic_issue_count == 3);
    const char *first = strstr(source, "\\ref(plain)");
    const char *second = strstr(source, "\\ref(plain, show: number)");
    const char *third = strstr(source, "\\ref(plain, show: label-title)");
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(report.semantic_issues[i].kind == LITRYN_SEMANTIC_UNNUMBERED_TARGET &&
              !strcmp(report.semantic_issues[i].label, "plain"));
    }
    CHECK(report.semantic_issues[0].origin.start == (size_t)(first - source) &&
          report.semantic_issues[1].origin.start == (size_t)(second - source) &&
          report.semantic_issues[2].origin.start == (size_t)(third - source));
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    puts("PASS a reference asking for the number of an unnumbered target, its label alone or "
         "with its title, is a located problem");
    return true;
}

/* A page's number read in text of a page whose numbering gives it none, by \\ref(show: page),
 * \\page-number or \\page-count, is a problem at the read (2009), standing as `?`, found once
 * the references settle; the document composes. A page with a number reads it, and a target set
 * on no page is no such problem. */
static bool unlabelled_page_reads(void)
{
    static const char source[] = "\\document(numbering: none)\n"
                                 "\\paginate(text){\\heading(h){A}\n\n"
                                 "See page \\ref(h, show: page) of \\page-count, here "
                                 "\\page-number.}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    const char *const reads[] = {"\\ref(h, show: page)", "\\page-count", "\\page-number"};
    size_t found = 0;
    for (size_t k = 0; k < 3; ++k)
    {
        const size_t at = (size_t)(strstr(source, reads[k]) - source);
        for (size_t i = 0; i < report.semantic_issue_count; ++i)
        {
            const litryn_semantic_issue *issue = &report.semantic_issues[i];
            found += issue->kind == LITRYN_SEMANTIC_UNLABELLED_PAGE && issue->origin.start == at &&
                     !strcmp(issue->label, k == 0 ? "h" : "");
        }
    }
    if (found != 3 || report.semantic_issue_count != 3)
        for (size_t i = 0; i < report.semantic_issue_count; ++i)
            fprintf(stderr, "issue %u at %zu\n", (unsigned)report.semantic_issues[i].kind,
                    report.semantic_issues[i].origin.start);
    CHECK(found == 3 && report.semantic_issue_count == 3);
    litryn_editor_session_destroy(s);
    /* Numbered, the same reads are no problem. */
    static const char numbered[] = "\\paginate(text){\\heading(h){A}\n\n"
                                   "See page \\ref(h, show: page) of \\page-count, here "
                                   "\\page-number.}\n";
    s = NULL;
    CHECK(compose(numbered, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK &&
          report.semantic_issue_count == 0);
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    puts("PASS a page's number read of a page that has none is a located problem at each read");
    return true;
}

/* A numbering format's braces and tab (LANGUAGE §8): `{{` and `}}` write a brace and `{tab}` a
 * tab in the label; a placeholder an element does not take, an unclosed brace or a lone `}` is a
 * problem at those bytes (3600, a list's 3601), and the default label stands in. */
static bool numbering_format_braces_and_faults(void)
{
    CHECK(semantics(IN_STORY("\\heading(b,numbering:\"{{{n}}}{tab}\"){B}\n"), 1, 0, "b", "{1}\t",
                    "B"));
    static const char source[] =
        "\\paginate(text){\\heading(numbering: \"Part {p}\"){A}\n\n"
        "\\heading(level: 2, numbering: \"{1}.{n\"){B}\n\n"
        "\\list(kind: numbered, numbering: \"{n}} {q}\"){\\item{c}}\n\n"
        "\\figure(f, numbering: \"Plate {{{n}}}\"){\\rectangle(width: 1in, height: 1in, "
        "fill: black)\\caption{D}}}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);

    static const struct
    {
        const char *at;
        size_t length;
        unsigned code;
    } faults[] = {{"{p}", 3, 3600}, {"{n\"", 2, 3600}, {"} {q}", 1, 3601}};

    bool found[3] = {false};
    for (size_t i = 0; i < report.semantic_issue_count; ++i)
    {
        const litryn_semantic_issue *issue = &report.semantic_issues[i];
        for (size_t k = 0; k < 3; ++k)
        {
            found[k] |= issue->kind == LITRYN_SEMANTIC_LABEL_OPTION &&
                        litryn_semantic_issue_code(issue) == faults[k].code &&
                        issue->origin.start == (size_t)(strstr(source, faults[k].at) - source) &&
                        issue->origin.length == faults[k].length;
        }
    }
    if (report.semantic_issue_count != 3 || !found[0] || !found[1] || !found[2])
        for (size_t i = 0; i < report.semantic_issue_count; ++i)
            fprintf(stderr, "issue %u at %zu+%zu\n", (unsigned)report.semantic_issues[i].kind,
                    report.semantic_issues[i].origin.start,
                    report.semantic_issues[i].origin.length);
    CHECK(report.semantic_issue_count == 3 && found[0] && found[1] && found[2]);
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    puts("PASS a numbering format writes braces and a tab, and its faults are located problems");
    return true;
}

/* A title asked of a target with none (a table with no caption, as an equation) is a
 * problem at the reference (2007), standing as `?`; a footnote with `numbering: none` is a problem
 * at the footnote (2008), numbered as by default. The document composes. */
static bool untitled_references_and_unmarked_footnotes(void)
{
    static const char source[] = "\\paginate(text){\\table(tides){\\row{\\cell{a}}}\n\n"
                                 "A \\ref(tides) B \\ref(tides, show: title) "
                                 "C\\footnote(numbering: none){Aside.} D "
                                 "\\ref(tides, show: label-title).}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    const size_t titled = (size_t)(strstr(source, "\\ref(tides, show: title)") - source);
    const size_t note = (size_t)(strstr(source, "\\footnote") - source);
    const size_t both = (size_t)(strstr(source, "\\ref(tides, show: label-title)") - source);
    bool untitled = false, unmarked = false, untitled_both = false;
    for (size_t i = 0; i < report.semantic_issue_count; ++i)
    {
        const litryn_semantic_issue *issue = &report.semantic_issues[i];
        untitled |= issue->kind == LITRYN_SEMANTIC_UNTITLED_TARGET &&
                    issue->origin.start == titled && !strcmp(issue->label, "tides");
        untitled_both |= issue->kind == LITRYN_SEMANTIC_UNTITLED_TARGET &&
                         issue->origin.start == both && !strcmp(issue->label, "tides");
        unmarked |=
            issue->kind == LITRYN_SEMANTIC_UNNUMBERED_FOOTNOTE && issue->origin.start == note;
    }
    if (report.semantic_issue_count != 3 || !untitled || !unmarked || !untitled_both)
        for (size_t i = 0; i < report.semantic_issue_count; ++i)
            fprintf(stderr, "issue %u at %zu\n", (unsigned)report.semantic_issues[i].kind,
                    report.semantic_issues[i].origin.start);
    CHECK(report.semantic_issue_count == 3 && untitled && unmarked && untitled_both);
    litryn_editor_session_destroy(s);
    CHECK(memory.live_count == 0);
    puts("PASS a title asked of an untitled target and an unmarked footnote are located problems");
    return true;
}

/* Which document layers do not print: one checked edit of \document(non-printing: [...]) per
 * change, one Undo step restoring the bytes; replay is exact. A reference into such a layer is a
 * located issue at the reference, and its story is not read, so its heading takes no number. */
static bool non_printing_layers(void)
{
    static const char source[] =
        "\\document(layers: [art, notes], default-layer: art)\n"
        "\\story(s, through: [f]){\\heading(shown, level: 1, numbering: arabic){Shown}\n\nSee "
        "\\ref(hidden).}\n"
        "\\story(n, through: [g]){\\heading(hidden, level: 1, numbering: arabic){Hidden}}\n"
        "\\page(p, width: 6in, height: 9in){\n"
        "  \\frame(f, x: 1in, y: 1in, width: 4in, height: 2in)\n"
        "  \\group(layer: notes){\\frame(g, x: 1in, y: 4in, width: 4in, height: 2in)}\n"
        "}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(report.semantic_issue_count == 0);
    litryn_editor_receipt receipt;
    litryn_u64 sequence = 1;
    const litryn_u64 before = litryn_editor_session_state(s).revision;
    static const size_t notes[] = {1}, missing[] = {2}, twice[] = {1, 1};
    litryn_editor_command set = {.sequence = ++sequence,
                                 .revision = before,
                                 .kind = LITRYN_EDITOR_NON_PRINTING,
                                 .layers = notes,
                                 .layer_count = 1};
    CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_state(s).revision > before);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    char copy[2048];
    CHECK(length < sizeof(copy));
    memcpy(copy, bytes, length);
    copy[length] = 0;
    /* One layer is written alone, as the editor writes a list of one. */
    CHECK(strstr(copy, "non-printing: notes") != NULL);
    CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK && receipt.replayed);
    /* The reference into the notes layer is an issue at the reference; the heading there is
     * unnumbered, the one printed is 1. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.semantic_issue_count == 1 &&
          report.semantic_issues[0].kind == LITRYN_SEMANTIC_NON_PRINTING_TARGET);
    const char *ref = strstr(copy, "\\ref(hidden)");
    CHECK(ref && report.semantic_issues[0].origin.start <= (size_t)(ref - copy) + 5 &&
          (size_t)(ref - copy) <= report.semantic_issues[0].origin.start);
    /* The same set again is no edit; a layer that does not exist, or one named twice, refuses. */
    const litryn_u64 written = litryn_editor_session_state(s).revision;
    litryn_editor_command again = {.sequence = ++sequence,
                                   .revision = written,
                                   .kind = LITRYN_EDITOR_NON_PRINTING,
                                   .layers = notes,
                                   .layer_count = 1};
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_state(s).revision == written);
    again.sequence = ++sequence;
    again.layers = missing;
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == written);
    again.sequence = ++sequence;
    again.layers = twice;
    again.layer_count = 2;
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == written);
    /* None removes the field, and Undo twice restores the original bytes exactly. */
    again.sequence = ++sequence;
    again.layers = NULL;
    again.layer_count = 0;
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length == strlen(source) && !memcmp(bytes, source, length));
    for (int i = 0; i < 2; ++i)
    {
        litryn_editor_command undo = {.sequence = ++sequence,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
    }
    bytes = litryn_editor_session_bytes(s, &length);
    CHECK(length == strlen(source) && !memcmp(bytes, source, length));
    litryn_editor_session_destroy(s);
    puts(
        "PASS non-printing layers: one checked edit each, Undo restores bytes, references refused");
    return true;
}

/* Decorations → Insert running head and Insert page count: a checked write at the end of an
 * artwork frame's text (inside the block wrapping it, if one does), one Undo step, exact replay, a
 * changed payload under one sequence refused; a missing artwork or frame, `\\body` text and a page
 * count with heading options change nothing.
 */
static bool decoration_fields(void)
{
    static const char source[] =
        "\\document(decorations:(first:[folio],rest:[head,folio,shown]))\n"
        "\\artwork(head){\\frame(chapter,x:1in,y:0.2in,width:3in,height:0.3in){Head}\n"
        "\\frame(section,x:4in,y:0.2in,width:3in,height:0.3in){}}\n"
        "\\style(fine,font-size:9pt)\n"
        "\\artwork(folio){\\frame(x:1in,y:10.4in,width:4in,height:0.3in){\\block(fine){Page "
        "\\page-number of }}}\n"
        "\\artwork(shown){\\frame(b,x:1in,y:10in,width:4in,height:0.3in){\\body}}\n"
        "\\paginate(main){\\heading(level: 1){One}\n\n\\heading(level: 2){Two}\n\nText.\n}\n";
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_u64 sequence = 10;
    litryn_editor_receipt receipt;

    const struct
    {
        const char *artwork, *frame;
        unsigned field, level, which, show;
        const char *written;
    } cases[] = {
        {"head", "chapter", 0, 1, 0, 2, "{Head \\ref(\\heading(level: 1), show: title)}"},
        {"head", "section", 0, 2, 1, 0, "{\\ref(\\heading(level: 2), which: first)}"},
        {"head", "section", 0, 0, 2, 1, "{\\ref(\\heading, which: last, show: number)}"},
        {"head", "section", 0, 2, 1, 3,
         "{\\ref(\\heading(level: 2), which: first, show: label-title)}"},
        /* Text wrapped in one block takes it inside the block, in its style. */
        {"folio", "", 1, 0, 0, 0, "{\\block(fine){Page \\page-number of \\page-count}}"},
        /* A `\\body` is text like any: the field follows it. */
        {"shown", "b", 0, 1, 0, 0, "{\\body \\ref(\\heading(level: 1))}"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const litryn_u64 before = litryn_editor_session_state(s).revision;
        litryn_editor_command set = {.sequence = ++sequence,
                                     .revision = before,
                                     .kind = LITRYN_EDITOR_DECORATION_FIELD,
                                     .furniture_field = cases[i].field,
                                     .frame_columns = cases[i].level,
                                     .composition_value = cases[i].which,
                                     .paragraph_choice = cases[i].show,
                                     .text = cases[i].frame,
                                     .length = strlen(cases[i].frame)};
        set.style = cases[i].artwork;
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        size_t size = 0;
        const unsigned char *now = litryn_editor_session_bytes(s, &size);
        char copy[2048];
        CHECK(size < sizeof(copy));
        memcpy(copy, now, size);
        copy[size] = 0;
        if (!strstr(copy, cases[i].written))
            fprintf(stderr, "wrote: %s\n", copy);
        CHECK(strstr(copy, cases[i].written) != NULL);
        /* What it wrote composes: the field is admitted where it was put. */
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK && receipt.replayed);
        set.paragraph_choice ^= 1;
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
        litryn_editor_command undo = {.sequence = ++sequence,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        now = litryn_editor_session_bytes(s, &size);
        CHECK(size == sizeof(source) - 1 && !memcmp(now, source, size));
    }

    const struct
    {
        const char *artwork, *frame;
        unsigned field, level, which, show;
    } refused[] = {
        {"nowhere", "", 0, 1, 0, 0},
        {"head", "nothing", 0, 1, 0, 0},
        {"folio", "", 1, 1, 0, 0},
        {"head", "", 0, 7, 0, 0},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        const litryn_u64 before = litryn_editor_session_state(s).revision;
        litryn_editor_command set = {.sequence = ++sequence,
                                     .revision = before,
                                     .kind = LITRYN_EDITOR_DECORATION_FIELD,
                                     .furniture_field = refused[i].field,
                                     .frame_columns = refused[i].level,
                                     .composition_value = refused[i].which,
                                     .paragraph_choice = refused[i].show,
                                     .text = refused[i].frame,
                                     .length = strlen(refused[i].frame)};
        set.style = refused[i].artwork;
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
              receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == before);
    }
    litryn_editor_session_destroy(s);
    puts("PASS a running head and the page count are written into an artwork frame's text");
    return true;
}

/* A figure's Outline title is its caption's words, and reveals the caption's first byte, whatever
 * space stands between the caption and the picture (an artwork's use, a shape, a group). */
static bool figure_title(const char *source)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_outline(s, litryn_editor_session_state(s).revision, 1048576,
                                        &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    char reveal[48];
    const size_t at = (size_t)(strstr(source, "Title}") - source);
    snprintf(reveal, sizeof(reveal), "\"reveal\":[%zu,%zu]", at, at + 5);
    const bool ok =
        strstr(json.data, "\"title\":\"Title\",") != NULL && strstr(json.data, reveal) != NULL;
    if (!ok)
    {
        fprintf(stderr, "figure title: %s\n", (const char *)json.data);
    }
    litryn_vector_destroy(&json);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return ok;
}

static bool figure_titles(void)
{
    static const char *const sources[] = {
        FIGURE_ART IN_STORY("A.\n\n\\figure{\\dot \\caption{Title}}\n"),
        FIGURE_ART IN_STORY("A.\n\n\\figure{\\dot\n\\caption{Title}}\n"),
        FIGURE_ART IN_STORY("A.\n\n\\figure{\\caption{Title} \\dot}\n"),
        IN_STORY("A.\n\n\\figure{\\rectangle(width:1in,height:1in) \\caption{Title}}\n"),
        FIGURE_ART IN_STORY(
            "A.\n\n\\figure{\\group(width:1in,height:1in){\\dot}  \\caption{Title}}\n"),
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(*sources); ++i)
    {
        CHECK(figure_title(sources[i]));
    }
    puts("PASS a figure's Outline title is its caption's words, revealing its first byte");
    return true;
}

/* Every numbered kind is one contract (LANGUAGE §8 "Numbered elements"): a list item and a note
 * take an id and are a reference's target, by label and by page; a figure or table can be left
 * out of \\contents; an equation takes a table's placement: `anchor: above`, `align` and `span`,
 * its number standing at the end of its measure (3345). */
#define TWO_PAGES "\"images/two.pdf\""

/* An object in text or a figure takes the options it takes on a page, with its anchor (LANGUAGE §5
 * "Anchored objects"): a page's place and layer are refused as a drawn shape's (3304), each at the
 * option. A group's arrangement, transform, mask, opacity, blend and effects and an image's PDF
 * page and box compose it: it is drawn as the same object in an artwork is, so it paints as a use
 * of that artwork does, in its line, on lines of its own and as a figure's picture. */
static bool text_object_options(void)
{
    /* Each object's options, then what follows them. */
    static const char *const composed[][2] = {
        {"\\group(width:1in,height:1in,opacity:50%", "){\\dot}"},
        {"\\group(width:1in,height:1in,rotation:90deg,origin:(x:0.5in,y:0.5in)", "){\\dot}"},
        {"\\group(rotation:90deg,origin:(x:0.5in,y:0.5in),skew:(x:0deg,y:0deg)", "){\\dot}"},
        {"\\group(width:1in,height:1in,shadow:black,blend:multiply", "){\\dot}"},
        {"\\group(width:1in,height:1in,mask:dot", "){\\dot}"},
        {"\\group(scale:50%", "){\\dot}"},
        {"\\image(" TWO_PAGES ",pdf-page:2", ")"},
        {"\\image(" TWO_PAGES ",pdf-page:2,height:2in", ")"},
        {"\\image(" TWO_PAGES ",pdf-box:media", ")"},
    };
    for (size_t i = 0; i < sizeof(composed) / sizeof(composed[0]); ++i)
    {
        char object[160], anchored[160], art[1024], text[1024];
        snprintf(object, sizeof(object), "%s%s", composed[i][0], composed[i][1]);
        snprintf(anchored, sizeof(anchored), "%s,anchor:above,align:end,x:2pt%s", composed[i][0],
                 composed[i][1]);
        snprintf(art, sizeof(art), FIGURE_ART "\\artwork(twin){%s}\n" IN_STORY("A \\twin b.\n"),
                 object);
        snprintf(text, sizeof(text), FIGURE_ART IN_STORY("A %s b.\n"), object);
        CHECK(composes(text) && same_page(art, text));
        snprintf(art, sizeof(art),
                 FIGURE_ART
                 "\\artwork(twin){%s}\n" IN_STORY("A.\n\\twin(anchor:above,align:end,x:2pt)\nB.\n"),
                 object);
        snprintf(text, sizeof(text), FIGURE_ART IN_STORY("A.\n%s\nB.\n"), anchored);
        CHECK(same_page(art, text));
        snprintf(art, sizeof(art),
                 FIGURE_ART
                 "\\artwork(twin){%s}\n" IN_STORY("\\figure(f){\\twin\n\\caption{C.}}\n"),
                 object);
        snprintf(text, sizeof(text), FIGURE_ART IN_STORY("\\figure(f){%s\n\\caption{C.}}\n"),
                 object);
        CHECK(same_page(art, text));
    }
    /* Its alternative text is the object's, and a PDF's page on a PNG is refused at it. */
    CHECK(composes(FIGURE_ART IN_STORY(
        "A \\group(width:1in,height:1in,opacity:50%,alt:\"Faded\"){\\dot} b.\n")));
    CHECK(refused_with(IN_STORY("A \\image(" FIGURE_FILE ",pdf-page:2) b.\n"), 3106, "pdf-page"));

    static const struct
    {
        const char *source, *at;
        size_t code;
    } refused[] = {
        {FIGURE_ART IN_STORY("A \\group(width:1in,height:1in,layer:x){\\dot} b.\n"), "layer", 3304},
        {IN_STORY("A \\image(" FIGURE_FILE ",area:(x:0in,y:0in,width:1in,height:1in)) b.\n"),
         "area", 3304},
        {FIGURE_ART IN_STORY("A \\dot(layer:x) b.\n"), "layer", 3304},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_with(refused[i].source, refused[i].code, refused[i].at));
    }
    puts("PASS an object in text takes its page options with its anchor, a composed one painted "
         "as a use of its artwork twin; a page's place and layer refused");
    return true;
}

/* An artwork's use in text takes every anchor a group holding it takes (LANGUAGE §5 "Anchored
 * objects"), and is set as that group is: on lines of its own, at its column's top or bottom or
 * in its margin. Written so beside text on its line, it stands out of its site (3320), as the
 * group does, whatever its name turns out to call. */
#define TICK_ART "\\artwork(tick){\\rectangle(x:0in,y:0in,width:0.3in,height:0.2in)}\n"

static bool anchored_uses(void)
{
    static const char *const anchors[] = {"above", "top", "bottom", "outside", "inside"};
    for (size_t i = 0; i < sizeof(anchors) / sizeof(anchors[0]); ++i)
    {
        char use[512], group[512];
        snprintf(use, sizeof(use),
                 TICK_ART IN_STORY("One line of text.\n\n\\tick(anchor: %s)\n\nAnd after.\n"),
                 anchors[i]);
        snprintf(
            group, sizeof(group),
            TICK_ART IN_STORY("One line of text.\n\n\\group(anchor: %s){\\tick}\n\nAnd after.\n"),
            anchors[i]);
        CHECK(composes(use));
        CHECK(same_page(use, group));
    }
    /* Scaled by its one length, as in its line. */
    CHECK(different_page(
        FIGURE_ART IN_STORY("A.\n\\dot(anchor: above, align: end, width: 2in)\nB.\n"),
        FIGURE_ART IN_STORY("A.\n\\dot(anchor: above, align: end)\nB.\n")));
    CHECK(same_page(
        TICK_ART IN_STORY("A.\n\\tick(anchor: above, align: end, x: 2pt)\nB.\n"),
        TICK_ART IN_STORY("A.\n\\group(anchor: above, align: end, x: 2pt){\\tick}\nB.\n")));
    CHECK(refused_with(FIGURE_ART IN_STORY("A \\dot(anchor: above) b.\n"), 3320, "\\dot"));
    CHECK(refused_with(FIGURE_ART IN_STORY("A.\n\\dot(anchor: top) b.\n"), 3320, "\\dot"));
    puts("PASS an artwork's use in text takes every anchor, set as a group holding it");
    return true;
}

static bool numbered_elements(void)
{
    CHECK(semantics(IN_STORY("\\list(kind: numbered){\n\\item{A}\n\\item(step){B}\n}\n"), 2, 0,
                    "step", "2.", ""));
    CHECK(semantics(IN_STORY("A\\footnote{N.} B\\footnote(n2){M.}\n"), 2, 0, "n2", "2", ""));
    CHECK(semantics(IN_STORY("A\\endnote(e1){N.}\n\n\\endnotes\n"), 2, 0, "e1", "1", ""));
    CHECK(composes(IN_STORY("\\list(kind: numbered){\n\\item(step){B}\n}\n\nStep "
                            "\\ref(step) on page \\ref(step, show: page), note \\ref(n) on "
                            "page \\ref(n, show: page).\\footnote(n){N.}\n")));
    CHECK(different_page(IN_STORY("\\list(kind: numbered){\n\\item(step){B}\n}\n\nStep "
                                  "\\ref(step).\n"),
                         IN_STORY("\\list(kind: numbered){\n\\item(step){B}\n}\n\nStep "
                                  "\\ref(step, show: page).\n")));
    /* `contents: false`: listed by nothing, set where written. */
    CHECK(same_page(IN_STORY("\\contents(\\figure)\n\n\\table(t, contents: false){\\row{a}}\n"),
                    IN_STORY("\\contents(\\figure)\n\n\\table(t){\\row{a}}\n")));
    CHECK(different_page(
        IN_STORY("\\contents(\\table)\n\n\\table(t, contents: false){\\row{a}\\caption{T.}}\n"),
        IN_STORY("\\contents(\\table)\n\n\\table(t){\\row{a}\\caption{T.}}\n")));
    CHECK(
        different_page(IN_STORY("\\contents(\\figure)\n\n\\figure(f, contents: false){\\rectangle("
                                "width: 1in, height: 1in, fill: black)\\caption{F.}}\n"),
                       IN_STORY("\\contents(\\figure)\n\n\\figure(f){\\rectangle(width: 1in, "
                                "height: 1in, fill: black)\\caption{F.}}\n")));
    CHECK(problem_at(IN_STORY("\\table(t, contents: 1){\\row{a}}\n"), "1)"));
    /* An equation's placement, set in the release's maths face. */
    litryn_vector stix;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &stix));
    const litryn_live_native_policy saved = session_native;
    session_native.math_font = (litryn_font_resource){.bytes = stix.data, .length = stix.length};
    CHECK(composes(IN_STORY("\\equation(e, anchor: above, align: start, span: all){a = b}\n")));
    CHECK(different_page(IN_STORY("\\equation(align: end){a = b}\n"),
                         IN_STORY("\\equation{a = b}\n")));
    CHECK(different_page(IN_STORY("\\equation(align: start){a = b}\n"),
                         IN_STORY("\\equation{a = b}\n")));
    CHECK(problem_at(IN_STORY("\\equation(anchor: top){a = b}\n"), "top"));
    CHECK(refused_with(
        "\\style(for: \\equation, numbering: arabic)\n" IN_STORY("\\equation(align: end){a = b}\n"),
        3345, "end"));
    session_native = saved;
    litryn_vector_destroy(&stix);
    return true;
}

/* `for:` restyles emphasis, importance, items and cells (LANGUAGE §6 "Matching"): each native
 * look is a built-in style below every declared one, filling only what they leave unset; an
 * item's `for: \\item` styles come before its list's. */
static bool native_looks_restyled(void)
{
    CHECK(same_page("\\style(for: \\emph, italic: false)\n" IN_STORY("A \\emph{b} c.\n"),
                    IN_STORY("A b c.\n")));
    CHECK(same_page("\\style(for: \\strong, font-weight: 400)\n" IN_STORY("A \\strong{b} c.\n"),
                    IN_STORY("A b c.\n")));
    CHECK(same_page("\\style(for: \\emph, font-weight: 700)\n" IN_STORY("A \\emph{b} c.\n"),
                    IN_STORY("A \\strong{\\emph{b}} c.\n")));
    CHECK(same_page("\\style(for: \\strong, italic: true)\n" IN_STORY("A \\strong{b} c.\n"),
                    IN_STORY("A \\strong{\\emph{b}} c.\n")));
    CHECK(different_page(
        "\\style(for: \\item, space-before: 20pt)\n" IN_STORY("\\list{\\item{A}\\item{B}}\n"),
        IN_STORY("\\list{\\item{A}\\item{B}}\n")));
    CHECK(same_page(
        "\\style(for: \\item, space-before: 20pt)\n"
        "\\style(for: \\list(level: 1), space-before: 2pt)\n" IN_STORY(
            "\\list{\\item{A}\\item{B}}\n"),
        "\\style(for: \\item, space-before: 20pt)\n" IN_STORY("\\list{\\item{A}\\item{B}}\n")));
    CHECK(same_page("\\style(for: \\cell, align: end)\n" IN_STORY(
                        "\\table(column-widths: [2in, 2in]){\\row{\\cell{a} | \\cell{b}}}\n"),
                    IN_STORY("\\table(column-widths: [2in, 2in]){\\row{\\cell(align: end){a} | "
                             "\\cell(align: end){b}}}\n")));
    /* A bare cell, written between `|` with no \\cell, takes them as a written one: its text,
     * paragraph and box properties, an empty one its box. */
    CHECK(same_page(
        "\\style(for: \\cell, align: end, italic: true, fill: (r: 250, g: 214, b: 160),\n"
        "  inset: 2pt)\n" IN_STORY("\\table(column-widths: [2in, 2in, 1in]){\\row{a | "
                                   "\\cell{b} |}}\n"),
        "\\style(for: \\cell, align: end, italic: true, fill: (r: 250, g: 214, b: 160),\n"
        "  inset: 2pt)\n" IN_STORY("\\table(column-widths: [2in, 2in, 1in]){\\row{\\cell{a} | "
                                   "\\cell{b} |}}\n")));
    CHECK(different_page("\\style(for: \\cell, fill: (r: 250, g: 214, b: 160))\n" IN_STORY(
                             "\\table(column-widths: [2in, 2in]){\\row{a |}}\n"),
                         IN_STORY("\\table(column-widths: [2in, 2in]){\\row{a |}}\n")));
    CHECK(
        same_page("\\style(for: \\cell, font-size: 14pt)\n" IN_STORY(
                      "\\table(column-widths: [2in, 2in]){\\row{a | b}}\n"),
                  IN_STORY("\\table(column-widths: [2in, 2in]){\\row{\\cell(font-size: 14pt){a} | "
                           "\\cell(font-size: 14pt){b}}}\n")));
    CHECK(refused_with("\\style(for: \\emph(level: 1), italic: false)\n" IN_STORY("A.\n"), 3043,
                       "level"));
    CHECK(
        refused_with("\\style(for: \\strike, italic: false)\n" IN_STORY("A.\n"), 3042, "\\strike"));
    return true;
}

/* An element's styles set its composition per property (LANGUAGE §6 "Resolution"): a level's
 * `for:` style setting one composition property keeps the general one's others, its own style's
 * too; two unrelated styles of one specificity setting one are refused (3169). */
static bool composition_per_property(void)
{
#define LEVEL_TWO(styles) styles IN_STORY("\\heading(level: 2){Centred}\n\nText.\n")
    const char *const split = LEVEL_TWO("\\style(for: \\heading, align: center)\n"
                                        "\\style(for: \\heading(level: 2), hyphenate: false)\n");
    CHECK(composes(split));
    CHECK(same_page(split, LEVEL_TWO("\\style(for: \\heading(level: 2), align: center, "
                                     "hyphenate: false)\n")));
    CHECK(
        different_page(split, LEVEL_TWO("\\style(for: \\heading(level: 2), hyphenate: false)\n")));
    CHECK(
        same_page("\\style(s, hyphenate: false)\n\\style(for: \\heading, align: center)\n" IN_STORY(
                      "\\heading(level: 2, style: s){Centred}\n\nText.\n"),
                  "\\style(s, hyphenate: false, align: center)\n" IN_STORY(
                      "\\heading(level: 2, style: s){Centred}\n\nText.\n")));
    CHECK(refused_with(LEVEL_TWO("\\style(for: \\heading, align: center)\n"
                                 "\\style(for: \\heading, align: end)\n"),
                       3169, "\\heading(level: 2)"));
    /* One built on the other refines it, whichever is declared first. */
    CHECK(same_page(LEVEL_TWO("\\style(b, base: a, for: \\heading, align: end)\n"
                              "\\style(a, for: \\heading, align: center, hyphenate: false)\n"),
                    LEVEL_TWO("\\style(for: \\heading, align: end, hyphenate: false)\n")));
    CHECK(same_page(LEVEL_TWO("\\style(a, for: \\heading, align: center, hyphenate: false)\n"
                              "\\style(b, base: a, for: \\heading, align: end)\n"),
                    LEVEL_TWO("\\style(for: \\heading, align: end, hyphenate: false)\n")));
#undef LEVEL_TWO
    return true;
}

/* The baseline grid reads a shared value as any absolute length does (LANGUAGE §8). */
static bool shared_baseline_grid(void)
{
#define GRID(let, grid) \
    let "\\style(basic, baseline-grid-align: true)\n\\document(style: basic, baseline-grid: " grid \
        ")\n" IN_STORY("One.\n\nTwo.\n")
    CHECK(composes(GRID("\\let(grid: 20pt)\n", "grid")));
    CHECK(same_page(GRID("\\let(grid: 20pt)\n", "grid"), GRID("", "20pt")));
    CHECK(different_page(GRID("\\let(grid: 20pt)\n", "grid"), GRID("", "30pt")));
#undef GRID
    return true;
}

/* Problems the catalogue names apart (protocol/problems.txt), each at the bytes it judges: two
 * `for:` styles at one specificity setting one property of an element (3169, as of an object), a
 * \\command that cannot be declared (3420) or is named like another (3168), text needing a family
 * the document lacks (3421), a page where none can stand (3422), a row making another number of
 * columns (3423) and a matrix not of six values (3424). */
static bool catalogue_problems(void)
{
    CHECK(refused_with("\\style(for: \\heading, font-size: 20pt)\n"
                       "\\style(for: \\heading, font-size: 30pt)\n" IN_STORY("\\heading{Hi} text"),
                       3169, "\\heading{Hi}"));
    CHECK(refused_with("\\command(x, inputs: (body: 1), value: body)\n" IN_STORY("y"), 3420,
                       "body: 1"));
    CHECK(refused_with("\\command(cite, value: 1)\n" IN_STORY("y"), 3420, "\\command(cite"));
    CHECK(refused_with("\\command(x, value: 1)\n\\command(x, value: 2)\n" IN_STORY("y"), 3168,
                       "\\command(x, value: 2)"));
    CHECK(refused_with("\\style(basic, font-family: \"Nope Sans\")\n"
                       "\\document(style: basic)\n" IN_STORY("hello"),
                       3421, "hello"));
    CHECK(refused_with(IN_STORY("\\list{\\item{x \\page{}}}"), 3422, "\\page{}"));
    CHECK(refused_with(IN_STORY("\\table{\\row{a | b}\\row{c}}"), 3423, "\\row{c}"));
    CHECK(refused_with("\\page(p, width: 3in, height: 3in){\\group(matrix: [1, 0, 0, 1]){"
                       "\\rectangle(width: 1in, height: 1in, fill: black)}}\n",
                       3424, "[1, 0, 0, 1]"));
    CHECK(refused_with("\\page(p, width: 3in, height: 3in){\\group(matrix: 1){"
                       "\\rectangle(width: 1in, height: 1in, fill: black)}}\n",
                       3424, "1){"));
    return true;
}

int main(void)
{
    static test_allocator_state fonts;
    CHECK(session_fonts(&fonts));
    CHECK(figure_titles());
    CHECK(outline_and_rename());
    CHECK(headings_where_blocks_stand());
    CHECK(untitled_references_and_unmarked_footnotes());
    CHECK(numbering_format_braces_and_faults());
    CHECK(non_printing_layers());
    CHECK(unnumbered_references());
    CHECK(unlabelled_page_reads());
    CHECK(subjects());
    CHECK(numbered_elements());
    CHECK(text_object_options());
    CHECK(anchored_uses());
    CHECK(native_looks_restyled());
    CHECK(generated_structure_is_read_only());
    CHECK(generated_contents());
    CHECK(long_strings_shown());
    CHECK(long_labels_shown());
    CHECK(margin_blocks());
    CHECK(notes());
    CHECK(placement_acceptance());
    CHECK(figure_forms());
    CHECK(figure_language_from_its_caption());
    CHECK(layout_explanations());
    CHECK(style_states());
    CHECK(style_cascade());
    CHECK(object_styles());
    CHECK(counters());
    CHECK(hyphenation_rules());
    CHECK(keeps());
    CHECK(roomless());
    CHECK(relative_lengths());
    CHECK(decoration_fields());
    CHECK(catalogue_problems());
    CHECK(composition_per_property());
    CHECK(shared_baseline_grid());
    CHECK(composes(IN_STORY("Hello \\ref(x).\n\n\\heading(x,level:1,numbering: arabic){Title}\n")));
    CHECK(composes(IN_STORY("A \\link(\"https://a.b\"){link} here.\n")));
    CHECK(composes(IN_STORY("\\list{\\item{One.}\\item{Two.}}\n")));
    CHECK(composes(IN_STORY("\\list(kind: numbered){\n\\item{One.}\n\\item{Two.}\n}\n")));
    CHECK(composes(IN_STORY("\\list{\\item{Outer.\n\\list{\\item{Inner.}}}\n\\item{Next.}}\n")));
    CHECK(composes(
        IN_STORY("Run \\verb[[tool --help]] today.\n\n\\list{\\item{A.}}\n\n\\verbatim[[x]]\n")));
    CHECK(composes(IN_STORY("\\list{\\item{A wrapped\n line.}}\nAfter.\n")));
    /* Authorization: nothing to execute needs no grant; Lua still does. */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        static const char plain[] = IN_STORY("Plain \\strong{prose}.\n");
        static const char lua[] = "\\command(x){ return doc.text('y') }\n";
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      plain, sizeof(plain) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_trusted(s) && litryn_editor_session_authorized(s));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(s);
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2, &policy, lua,
                                                      sizeof(lua) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_authorized(s));
        /* Untrusted it renders, each Lua call a needs-trust stand-in (LANGUAGE §9). */
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        litryn_editor_session_destroy(s);

        /* A value: command runs no Lua; anything the scan cannot prove to be one counts as Lua. */
        const struct
        {
            const char *source;
            bool authorized;
        } commands[] = {
            {"\\command(gutter, inputs: (n: 1), subject: n, value: n * 4.5mm)\n", true},
            {"\\command(gutter, inputs: (n: 1), value: n * 4.5mm)\n\\command(x){ }\n", false},
            {"\\command(x, inputs: (s: \")\"), value: 1)\n", true},
            {"\\command(x, inputs: (s: \")\")){ }\n", false},
            {"\\command(x, inputs: (s: 1) -- )\n){ }\n", false},
            {"\\command(x, value: 1)\n  { }\n", false},
            {"\\command(x, value: 1", false},
            {"\\let(margin:1in)\n"
             "\\command(lines, inputs: (count: integer, leading: 0.25in), subject: count, value: "
             "count * leading)\n"
             "\\story(a,through:[left]){Alpha words.}\n"
             "\\page(p,width:6in,height:9in){\n"
             "  \\frame(left,x:margin,y:1in,width:2in,height:\\lines(8))\n"
             "}\n",
             true},
        };

        for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
        {
            CHECK(litryn_editor_session_create_with_files(
                      test_allocator_make(&memory), 3, &policy, commands[i].source,
                      strlen(commands[i].source), NULL, 0, NULL, &s) == LITRYN_OK);
            if (litryn_editor_session_authorized(s) != commands[i].authorized)
                fprintf(stderr, "authorization %zu: %s\n", i, commands[i].source);
            CHECK(litryn_editor_session_authorized(s) == commands[i].authorized);
            /* Nothing to trust: a value-only document publishes untrusted. */
            if (commands[i].authorized)
            {
                const litryn_result prepared = litryn_editor_session_prepare(s, &report);
                if (prepared != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
                    fprintf(stderr, "prepare %zu: %d phase %d status %d document %d\n", i, prepared,
                            report.phase, report.status, report.document.outcome);
                CHECK(prepared == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            }
            litryn_editor_session_destroy(s);
        }
    }
    /* Counters, restarted levels, unnumbered headings and title text. */
    CHECK(semantics(
        IN_STORY(
            "\\heading(level:1,numbering: arabic){A}\n\\heading(level:2,numbering: arabic){B}\n"
            "\\heading(x,level:2,numbering: arabic){C \\strong{bold}}\n"
            "\\heading(level:1,numbering: arabic){D}\n"),
        4, 0, "x", "1.2", "C bold"));
    CHECK(semantics(IN_STORY("\\heading(x,level:2){Plain}\n"), 1, 0, "x", "", "Plain"));
    /* Duplicate and missing labels are issues, not structure refusals. */
    CHECK(semantics(IN_STORY("\\heading(x,level:1){A}\n\\heading(x,level:1){B}\n"), 2, 1, NULL,
                    NULL, NULL));
    CHECK(semantics(IN_STORY("\\ref(nope) and \\link(nothing){text}\n"), 0, 2, NULL, NULL, NULL));
    /* Labels survive unrelated edits: only their own spelling identifies them. */
    CHECK(semantics(IN_STORY("Intro words before.\n\n\\heading(x,level:1,numbering: arabic){A}\n"),
                    1, 0, "x", "1", "A"));
    /* Counter options (LANGUAGE §8): numbering by style or format, through a `for:` style or a
     * named one, {k} heading numbers, start:, and none. */
    {
#define COUNTED \
    "\\style(for: \\heading(level: 1), numbering: \"Chapter {n}\")\n" \
    "\\style(for: \\heading(level: 2), numbering: arabic)\n" \
    "\\style(for: \\figure, numbering: \"Fig. {1}.{n}\")\n" \
    "\\style(appendix, numbering: \"Appendix {n:A}\")\n" \
    "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:1,g:2,b:3))}\n" \
    "\\paginate(t,width:5in,height:7in){\\heading(one){One}\n\n" \
    "\\heading(sub,level:2){Sub}\n\n" \
    "\\figure(f1){\\group(width:1in,height:1in){\\dot}\\caption{First}}\n\n" \
    "\\heading(two){Two}\n\n" \
    "\\figure(f2){\\group(width:1in,height:1in){\\dot}\\caption{Second}}\n\n" \
    "\\figure(f3,numbering:none){\\group(width:1in,height:1in){\\dot}\\caption{Plain}}\n\n" \
    "\\heading(app,style:appendix,start:1){Tables}\n\n" \
    "\\heading(roman,level:2,numbering:\"{1}-{n:i}\"){Roman}}\n"

        static const struct
        {
            const char *label, *number;
        } labels[] = {{"one", "Chapter 1"},  {"sub", "1.1"},     {"f1", "Fig. 1.1"},
                      {"two", "Chapter 2"},  {"f2", "Fig. 2.1"}, {"f3", ""},
                      {"app", "Appendix A"}, {"roman", "A-i"}};

        for (size_t i = 0; i < sizeof(labels) / sizeof(*labels); ++i)
        {
            const char *titles[] = {"One",    "Sub",   "First",  "Two",
                                    "Second", "Plain", "Tables", "Roman"};
            CHECK(semantics(COUNTED, 11, 0, labels[i].label, labels[i].number, titles[i]));
        }
#undef COUNTED
        /* Text takes any colour value (LANGUAGE §5); a colour it cannot read is refused. */
        CHECK(composes("\\let(rust:(r:180,g:80,b:40))\n"
                       "\\style(warm,color:\\tint(rust,amount:60%))\n" IN_STORY(
                           "\\color(rust){a} \\format(warm){b} \\color(black){c} "
                           "\\color((gray:50%)){d}\n")));
        CHECK(refuses(IN_STORY("\\color(rust){a}\n")));
        CHECK(refuses("\\let(side:1in)\n" IN_STORY("\\color(side){a}\n")));
        CHECK(refuses(IN_STORY("\\color(\\tint(black)){a}\n")));
        /* A swatch through the session: one checked edit, one Undo step, exact replay, and a
         * changed payload under the same sequence refused. */
        {
            static const char swatched[] = "\\let(rust:(r:180,g:80,b:40))\n"
                                           "\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,"
                                           "width:1in,height:1in,fill:(r:1,g:2,b:3))}\n";
            test_allocator_state memory = {0};
            litryn_editor_session *session = NULL;
            litryn_live_report report;
            CHECK(compose(swatched, &memory, &session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            litryn_editor_receipt receipt;
            litryn_editor_command set = {.sequence = 2,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_GRAPHIC_PAINT,
                                         .text = "rust",
                                         .length = 4};
            /* The rectangle has no id: it is node 0, `#0`. */
            set.style = "#0";
            CHECK(litryn_editor_session_execute(session, &set, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            size_t size = 0;
            const unsigned char *now = litryn_editor_session_bytes(session, &size);
            char copy[512];
            CHECK(size < sizeof(copy));
            memcpy(copy, now, size);
            copy[size] = 0;
            CHECK(strstr(copy, "height:1in,fill:rust)") != NULL);
            CHECK(litryn_editor_session_execute(session, &set, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            set.text = "ruby";
            CHECK(litryn_editor_session_execute(session, &set, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            litryn_editor_command undo = {.sequence = 3,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            now = litryn_editor_session_bytes(session, &size);
            CHECK(size == sizeof(swatched) - 1 && !memcmp(now, swatched, size));
            set = (litryn_editor_command){.sequence = 4,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_GRAPHIC_PAINT,
                                          .text = "nothing",
                                          .length = 7};
            /* The rectangle has no id: it is node 0, `#0`. */
            set.style = "#0";
            CHECK(litryn_editor_session_execute(session, &set, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK);
            litryn_editor_session_destroy(session);
        }
        /* `numbered:` is no option; a format reads only its placeholders. */
        CHECK(refuses(IN_STORY("\\heading(numbered: true){A}\n")));
        CHECK(refuses(IN_STORY("\\heading(numbering: \"{x}\"){A}\n")));
        CHECK(refuses(IN_STORY("\\heading(numbering: greek){A}\n")));
        CHECK(refuses(IN_STORY("\\heading(start: 0){A}\n")));
        /* A style's numbering format that does not read is left out, its default in force. */
        CHECK(stands_in("\\style(for: \\heading(level: 1), numbering: \"{n\")\n" IN_STORY("A\n")));
    }
    /* Explicit reading order drives counters, not declaration or page order. */
    CHECK(semantics("\\document(reading-order:[b,a])\n"
                    "\\page(p,width:6in,height:9in){\n"
                    "  \\frame(fa,x:1in,y:1in,width:4in,height:2in)\n"
                    "  \\frame(fb,x:1in,y:4in,width:4in,height:2in)\n"
                    "}\n"
                    "\\story(a,through:[fa]){\\heading(first,level:1,numbering: arabic){A}}\n"
                    "\\story(b,through:[fb]){\\heading(second,level:1,numbering: arabic){B}}\n"
                    "\n"
                    "\n",
                    2, 0, "first", "2", "A"));
    /* Without one, text reads in page order: a story at its first frame, frames on one page in
     * source order, a paginate at its first page; declaration order does not count. */
    CHECK(semantics("\\page(p,width:6in,height:9in){\n"
                    "  \\frame(fb,x:1in,y:1in,width:4in,height:2in)\n"
                    "  \\frame(fa,x:1in,y:4in,width:4in,height:2in)\n"
                    "}\n"
                    "\\paginate(c){\\heading(third,level:1,numbering: arabic){C}}\n"
                    "\\story(a,through:[fa]){\\heading(second,level:1,numbering: arabic){A}}\n"
                    "\\story(b,through:[fb]){\\heading(first,level:1,numbering: arabic){B}}\n",
                    3, 0, "third", "3", "C"));
    CHECK(semantics("\\paginate(c){\\heading(first,level:1,numbering: arabic){C}}\n"
                    "\\page(p,width:6in,height:9in){\n"
                    "  \\frame(fa,x:1in,y:1in,width:4in,height:2in)\n"
                    "}\n"
                    "\\story(a,through:[fa]){\\heading(second,level:1,numbering: arabic){A}}\n",
                    2, 0, "second", "2", "A"));
    /* An unplaced story is laid out nowhere and read nowhere: it gets no number. */
    CHECK(semantics("\\document(reading-order:[b])\n"
                    "\\page(p,width:6in,height:9in)\n"
                    "\\story(a,through:[]){\\heading(side,level:1,numbering: arabic){A}}\n"
                    "\\story(b,through:[]){Main.}\n",
                    1, 0, "side", "", "A"));
    /* Naming the unplaced text first does not give it a frame or
     * make the first visible heading start at two. */
    CHECK(semantics("\\document(reading-order:[side,main])\n"
                    "\\story(side,through:[]){\\heading(draft,numbering: arabic){Draft}}\n"
                    "\\paginate(main){\\heading(start,numbering: arabic){Chapter}}\n",
                    2, 0, "start", "1", "Chapter"));
    /* Items count from start, per list. */
    CHECK(semantics(
        IN_STORY("\\list(kind: numbered, start:3){\\item{A}\\item{B}}\n\\list{\\item{C}}\n"), 3, 0,
        NULL, NULL, NULL));
    /* Receiving contexts refuse with the construct located, never silently. */
    CHECK(refuses(IN_STORY("\\item{Outside a list.}\n")));
    CHECK(refuses(IN_STORY("\\caption{Outside a figure.}\n")));
    /* A list stands inside a paragraph, which goes on after it (LANGUAGE §12). */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(compose(IN_STORY("Inline \\list{\\item{A}} in prose.\n"), &memory, &s, &report) ==
                  LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_editor_session_destroy(s);
    }
    CHECK(refuses(IN_STORY("Inline \\emph{\\contents(\\heading)} in prose.\n")));
    CHECK(refuses(IN_STORY("\\strong{\\list{\\item{A}}}\n")));
    CHECK(refuses(IN_STORY("\\list{Plain text is not an item.}\n")));
    CHECK(refuses(
        IN_STORY("\\list{\\item{A \\emph{\\heading(level:1){In a formatting command.}}}}\n")));
    CHECK(refuses(IN_STORY("\\list(kind:numbered,start:-1){\\item{A}}\n")));
    /* A list's kind says whether it is numbered (LANGUAGE "Lists"): a bulleted list's own
     * numbering or start (3349) and a numbered list's own marker (3350) are problems where
     * written, the list standing in as its bytes; `numbering: none` turns a numbered list's counter
     * off; a style setting what a kind does not use is ignored. */
    {
        static const struct
        {
            const char *source, *at;
            litryn_publishing_hint hint;
        } wrong[] = {
            {IN_STORY("\\list(numbering:roman){\\item{A}}\n"), "roman",
             LITRYN_PUBLISHING_HINT_LIST_COUNTER},
            {IN_STORY("\\list(kind:bulleted,start:3){\\item{A}}\n"), "3)",
             LITRYN_PUBLISHING_HINT_LIST_COUNTER},
            {IN_STORY("\\list(kind:numbered,marker:\"-\"){\\item{A}}\n"),
             "marker:", LITRYN_PUBLISHING_HINT_LIST_MARKER},
        };

        for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); ++i)
        {
            test_allocator_state memory = {0};
            litryn_editor_session *s = NULL;
            litryn_live_report report;
            CHECK(compose(wrong[i].source, &memory, &s, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK);
            /* The call stands in as its bytes, listed with the option's problem where written. */
            litryn_editor_problem problems[4];
            const size_t listed = litryn_editor_session_problems_from(s, &report, 0, problems, 4);
            bool found = false;
            for (size_t k = 0; k < listed; ++k)
            {
                found |= problems[k].code ==
                             LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)wrong[i].hint &&
                         problems[k].from ==
                             (size_t)(strstr(wrong[i].source, wrong[i].at) - wrong[i].source);
            }
            CHECK(found);
            litryn_editor_session_destroy(s);
        }
        CHECK(
            composes(IN_STORY("\\list(kind:numbered,numbering:none,marker-gap:1em){\\item{A}}\n")));
        CHECK(composes(IN_STORY("\\list(marker:\"-\",marker-gap:1em){\\item{A}}\n")));
        CHECK(composes("\\style(st,numbering:roman,marker:\"x\")\n" IN_STORY(
            "\\list(style:st){\\item{A}}\n\n\\list(kind:numbered,style:st){\\item{B}}\n")));
    }
    CHECK(refuses(IN_STORY("\\ref\n")));
    CHECK(refuses(IN_STORY("\\ref(\"string\")\n")));
    /* A heading kind is read on a page and has no page of its own to show. */
    CHECK(refuses(IN_STORY("\\ref(\\heading,show:page)\n")));
    /* A running head is read after layout (LANGUAGE §8): in a text owner it would make
     * pagination depend on its own result, refused where it stands until it settles like a page
     * reference. Repeated text admits it. The page fields settle in a text owner's text. */
    CHECK(problem_at(IN_STORY("\\heading(level: 1){A}\n\nSee \\ref(\\heading(level: 1)).\n"),
                     "\\heading(level: 1))"));
    CHECK(problem_at(IN_STORY("See \\ref(\\heading, show: title).\n"), "\\heading, show"));
    CHECK(problem_at("\\page(p,width:4in,height:4in){\\frame(c,x:1in,y:1in,width:2in,height:1in){"
                     "\\ref(\\heading(level: 1), show: title)}}\n",
                     "\\heading(level: 1), show"));
    CHECK(composes(IN_STORY("Of \\page-count() pages.\n")));
    /* A command's options end its name (LANGUAGE §12 "Tokens"); a group after a command that
     * takes no body, `{}` included, is a syntax problem. */
    CHECK(composes(IN_STORY("\\heading(t){T}\n\nSee \\ref(t)s.\n")));
    CHECK(refuses(IN_STORY("\\heading(t){T}\n\nSee \\ref(t){}s.\n")));
    CHECK(composes(IN_STORY("\\contents()\n\n\\heading{T}\n")));
    CHECK(composes(IN_STORY("A\\endnote{N}.\n\n\\endnotes()\n")));
    CHECK(refuses(IN_STORY("\\heading(t){T}\n\nSee \\ref(t){s}.\n")));
    CHECK(refuses(IN_STORY("A\\endnote{N}.\n\n\\endnotes{N}\n")));
    CHECK(composes(DECORATED("\\ref(\\heading(level: 1), show: title)")));
    CHECK(composes(DECORATED("\\ref(\\heading, which: last, show: label)")));
    CHECK(
        composes(DECORATED("\\ref(\\heading(level: 2), which: first, from: main, show: number)")));
    CHECK(composes(DECORATED("\\page-number() of \\page-count()")));
    CHECK(problem_at(DECORATED("\\ref(\\heading(level: 7))"), "7))"));
    CHECK(problem_at(DECORATED("\\ref(\\heading(kind: one))"), "kind"));
    CHECK(problem_at(DECORATED("\\ref(\\figure)"), "\\figure"));
    CHECK(problem_at(DECORATED("\\ref(\\heading, which: middle)"), "middle"));
    CHECK(problem_at(DECORATED("\\ref(\\heading, from: nowhere)"), "nowhere"));
    CHECK(problem_at(DECORATED("\\ref(\\heading, show: page)"), "page)"));
    CHECK(problem_at(IN_STORY("\\heading(t, level: 1){T}\n\n\\ref(t, which: first)\n"), "first"));
    CHECK(problem_at(IN_STORY("\\heading(t, level: 1){T}\n\n\\ref(t, from: main)\n"), "main)\n"));
    CHECK(composes(IN_STORY("\\heading(t, level: 1){T}\n\n\\ref(t, show: label)\n")));
    CHECK(refuses(IN_STORY("\\link{No target.}\n")));
    CHECK(refuses(IN_STORY("\\link(\"a\",target:b){Both.}\n")));
    CHECK(composes(IN_STORY("Page \\page-number().\n")));
    CHECK(refuses(IN_STORY("\\figure{\\caption{one}\\caption{two}}\n")));
    CHECK(refuses(IN_STORY("\\figure{unattached words}\n")));
    CHECK(refuses(IN_STORY("\\figure{" FIGURE_IMAGE("", "\"images/absent.png\"") "}\n")));
    CHECK(refuses(IN_STORY("\\heading(level:7){Bad level.}\n")));
    puts("PASS native semantic vocabulary");
    return 0;
}
