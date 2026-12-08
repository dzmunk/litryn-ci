#include "authored_lower.h"
#include "editor_protocol.h"
#include "editor_session.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "native_scene.h"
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

/* Complete composition of one source through the session's canonical route. */
static litryn_result compose(const char *source, test_allocator_state *memory,
                             litryn_editor_session **out, litryn_live_report *report)
{
    litryn_live_policy policy = session_policy();
    litryn_result r = litryn_editor_session_create(test_allocator_make(memory), 42, &policy, source,
                                                   strlen(source), out);
    /* The project holds one picture, at the path the editor gives its bytes (FIGURE_FILE). */
    r = r != LITRYN_OK
            ? r
            : litryn_editor_session_library_supply(*out, "images/27f45f710ae1d156.png",
                                                   test_png_bytes, sizeof(test_png_bytes));
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_editor_command command = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    r = litryn_editor_session_execute(*out, &command, &receipt);
    return r != LITRYN_OK ? r : litryn_editor_session_prepare(*out, report);
}

static bool refuses(const char *source)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    const bool refused = r == LITRYN_OK && report.status != LITRYN_OK;
    if (!refused)
    {
        fprintf(stderr, "expected refusal r=%d status=%d: %s\n", (int)r, (int)report.status,
                source);
    }
    litryn_editor_session_destroy(s);
    return refused;
}

/* Whether the source-derived index says a story may hold a call, which evaluation indexes again
 * on every publication. */
static bool index_calls(const char *text, bool expected)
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
    CHECK(litryn_publishing_build(a, source, (litryn_source_id){7}, authored, &graph) ==
              LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    const bool calls = x->calls;
    const litryn_semantic_story *stories = x->stories.data;
    bool story_calls = false;
    for (size_t i = 0; i < x->stories.length; ++i)
    {
        story_calls = story_calls || stories[i].calls;
    }
    litryn_publishing_destroy(graph.result);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    if (calls != expected || story_calls != expected)
    {
        fprintf(stderr, "calls %d, a story's %d: %s\n", calls, story_calls, text);
    }
    CHECK(calls == expected && story_calls == expected);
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
    CHECK(litryn_publishing_build(a, source, (litryn_source_id){7}, authored, &graph) ==
              LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    if (x->entries.length != entries || x->issues.length != issues)
    {
        fprintf(stderr, "entries=%zu issues=%zu: %s\n", x->entries.length, x->issues.length, text);
    }
    CHECK(x->entries.length == entries && x->issues.length == issues);
    if (label)
    {
        const litryn_semantic_entry *e = litryn_semantic_find_label(x, label);
        if (e && (strcmp(e->number, number) || strcmp(e->title, title)))
        {
            fprintf(stderr, "%s: number \"%s\" title \"%s\"\n", label, e->number, e->title);
        }
        CHECK(e && !strcmp(e->number, number) && !strcmp(e->title, title));
    }
    litryn_publishing_destroy(graph.result);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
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
        const size_t n = litryn_editor_session_problems(s, &report, problems, 4);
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
                 "\\link(\"https://example.org\"){out}\n");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 9, &policy, source,
                                       strlen(source), &s) == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_outline(s, 1, 1048576, &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const char *text = json.data;
    CHECK(strstr(text, "\"number\":\"1\",\"title\":\"Intro\",\"label\":\"intro\"") != NULL);
    CHECK(strstr(text, "\"number\":\"1.1\",\"title\":\"More\"") != NULL);
    CHECK(strstr(text, "\"url\":true") != NULL);
    litryn_vector_destroy(&json);
    CHECK(litryn_editor_session_outline(s, 2, 1048576, &json) == LITRYN_ERROR_REVISION_MISMATCH);

    litryn_editor_command rename = {.sequence = 1,
                                    .revision = 1,
                                    .kind = LITRYN_EDITOR_LABEL_RENAME,
                                    .text = "more",
                                    .length = 4};
    memcpy(rename.style.bytes, "intro", 6);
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
                 "\\link(\"https://example.org\"){out}\n");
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

/* Ids and targets are subjects, written first without a name (LANGUAGE_12 §2): their names are no
 * options, refused at their own bytes. A rename rewrites the subjects, and a heading's level
 * defaults to 1. */
static bool refuses_at(const char *source, const char *at);

static bool subjects(void)
{
    CHECK(composes(IN_STORY("\\heading{Level one by default}\n")));
    static const char *const named[][2] = {
        {IN_STORY("\\heading(id: a){A}\n"), "id: a"},
        {IN_STORY("\\heading(level: 2, id: a){A}\n"), "id: a"},
        {IN_STORY("\\heading(a){A}\n\nSee \\ref(to: a).\n"), "to: a"},
        {IN_STORY("\\heading(a){A}\n\nSee \\link(to: a){it}.\n"), "to: a"},
        {IN_STORY("\\link(to: \"https://example.org\"){out}\n"), "to: \""},
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(*named); ++i)
    {
        CHECK(refuses_at(named[i][0], named[i][1]));
    }
    /* `of:` holding a selector is an unknown option holding a call, refused like any other. */
    CHECK(refuses(IN_STORY("\\contents(of: \\heading)\n\n\\heading{One}\n")));
    CHECK(refuses_at(IN_STORY("\\contents(of: 1)\n"), "of: 1"));
    static const char source[] = IN_STORY("\\heading(a){A}\n\nSee \\ref(a) and \\link(a){it}.\n");
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 9, &policy, source,
                                       strlen(source), &s) == LITRYN_OK);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_outline(s, 1, 1048576, &json) == LITRYN_OK);
    CHECK(litryn_vector_append(&json, "", 1) == LITRYN_OK);
    CHECK(strstr(json.data, "\"number\":\"\",\"title\":\"A\",\"label\":\"a\"") ||
          strstr(json.data, "\"title\":\"A\",\"label\":\"a\""));
    litryn_vector_destroy(&json);
    litryn_editor_command rename = {
        .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_LABEL_RENAME, .text = "b", .length = 1};
    memcpy(rename.style.bytes, "a", 2);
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
    CHECK(refuses_at(IN_STORY("\\contents(\\table, depth: 2)\n"), "2)"));
    CHECK(refuses(IN_STORY("\\contents(\\table(id: a))\n")));
    CHECK(refuses(IN_STORY("\\contents(\\heading(level: 1))\n")));
    CHECK(refuses(IN_STORY("\\contents(heading)\n")));
    CHECK(refuses(IN_STORY("\\outline\n")));
    CHECK(refuses(IN_STORY("Inline \\contents here.\n")));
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
    CHECK(litryn_publishing_build(a, source, (litryn_source_id){7}, authored, &graph) ==
              LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    const litryn_semantic_entry *entries = x->entries.data;
    char got[256] = {0};
    size_t used = 0;
    for (size_t i = 0; i < x->entries.length; ++i)
    {
        if (entries[i].kind == LITRYN_SEMANTIC_NOTE)
        {
            const int n = snprintf(got + used, sizeof(got) - used, "%s%s|",
                                   entries[i].level == 1 ? "F" : "", entries[i].number);
            CHECK(n > 0 && (size_t)n < sizeof(got) - used);
            used += (size_t)n;
        }
    }
    const litryn_semantic_issue *issues = x->issues.data;
    size_t loose = 0;
    for (size_t i = 0; i < x->issues.length; ++i)
    {
        loose += issues[i].kind == LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED;
    }
    if (strcmp(got, labels) || loose != uncollected || loose != x->issues.length)
    {
        fprintf(stderr, "notes [%s] issues %zu of %zu: %s\n", got, loose, x->issues.length, text);
    }
    CHECK(!strcmp(got, labels) && loose == uncollected && loose == x->issues.length);
    litryn_publishing_destroy(graph.result);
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
    const size_t n = litryn_editor_session_problems(s, &report, problems, 8);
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

/* Layout refuses `source` with problem `code` located at `at` (its first occurrence). */
static bool refused_with(const char *source, size_t code, const char *at)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    CHECK(compose(source, &memory, &s, &report) == LITRYN_OK);
    litryn_editor_problem problems[8];
    const size_t n = litryn_editor_session_problems(s, &report, problems, 8);
    const size_t want = (size_t)(strstr(source, at) - source);
    bool found = false;
    for (size_t i = 0; i < n; ++i)
    {
        found = found || (problems[i].code == code && problems[i].from == want);
    }
    if (!found)
    {
        fprintf(stderr, "expected problem %zu at %zu, status %d:", code, want, (int)report.status);
        for (size_t i = 0; i < n; ++i)
        {
            fprintf(stderr, " %zu@%zu", problems[i].code, problems[i].from);
        }
        fprintf(stderr, ": %s\n", source);
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count);
    return found;
}

/* Footnotes and endnotes (LANGUAGE_12 §8): two counters in reading order, "{n}" by default, a
 * `for:` style's or the note's own numbering, `start:`, a restart at the headings a format reads;
 * an endnote is collected by an \\endnotes after it in its own text; footnotes compose. A keep
 * group that no fresh column top holds, with or without a footnote's demand, stops a paginate's
 * growth and is refused at its first unplaced line (problem 3091), never pages added without end.
 */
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
    CHECK(refuses(IN_STORY("A\\endnote{x}\n\nText \\endnotes here.\n")));
    CHECK(refuses(IN_STORY("A\\endnote{B\\endnote{c}}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(level: 2){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(numbering: bogus){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(start: 0){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote(mark-style: nope){x}\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote\n\n\\endnotes\n")));
    CHECK(refuses(IN_STORY("A\\endnote{x}\n\n\\endnotes(depth: 2)\n")));
    CHECK(refuses(IN_STORY("A\\endnote{\\heading{H}}\n\n\\endnotes\n")));
    CHECK(refuses("\\style(for: \\endnote, mark-style: nope)\n" IN_STORY("A.\n")));
    CHECK(refuses("\\style(for: \\endnote(level: 2), font-size: 9pt)\n" IN_STORY("A.\n")));
    /* A located problem that blocks output: an endnote nothing collects, also in a document whose
     * calls make an evaluated index. */
    CHECK(blocked_with(IN_STORY("A\\endnote{x}.\n"), 2004, "\\endnote"));
    CHECK(blocked_with("\\command(y){ return doc.text('y') }\n" IN_STORY("A\\endnote{x}\\y.\n"),
                       2004, "\\endnote"));
    /* A paragraph one line longer than a column with widows: 2, and one that fills a column but
     * for its last line's footnote, which takes the room that line needs. */
    CHECK(refused_with(
        "\\style(base,leading:14pt,space-before:0pt,space-after:0pt,orphans:2,widows:2)\n"
        "\\paginate(a,width:3in,height:2.4in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(base){one\\newline{}two\\newline{}three\\newline{}four\\newline{}five"
        "\\newline{}six\\newline{}seven\\newline{}eight\\newline{}nine\\newline{}ten}\n}\n",
        3091, "one"));
    CHECK(refused_with(
        "\\style(base,leading:14pt,space-before:0pt,space-after:0pt,orphans:2,widows:2)\n"
        "\\style(for: \\footnote, font-size: 8pt, leading: 10pt, space-before: 6pt)\n"
        "\\paginate(a,width:3in,height:2.4in,margin:0.25in,columns:2,gutter:0.2in){"
        "\\block(base){one\\newline{}two\\newline{}three\\newline{}four\\newline{}five"
        "\\newline{}six\\newline{}seven\\newline{}eight\\newline{}nine\\footnote{A note.}}\n}\n",
        3091, "one"));
    /* Text wrap (STATUS "Text wrap"): problems 3119, 3121 and 3122, each located; a wrap on an
     * object written in text is refused at its value as other realization refusals are. */
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:1in,"
                       "height:1in,wrap:bounds,wrap-side:middle)}\n",
                       3119, "middle"));
    CHECK(refused_with("\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
                       "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:3in,"
                       "height:3in)}\n\\story(s,through:[a]){A.\n\n\\group(anchor:top,width:1in,"
                       "height:1in,wrap:bounds){\\tag}\n\nB.}\n",
                       1000 + LITRYN_LIVE_EVALUATION, "bounds"));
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
    /* Beside a wrap each its own (W5c): a list (above), a drop cap, a first line's style and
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
    /* Footnotes beside a wrap (W5a): a wrap reaching into its column's notes, at the note's text
     * (3159). An object at its column's top moving lines into a wrap (W5b): at the object, 3160. */
    CHECK(refused_with(
        "\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:3in,width:2in,height:0.4in,wrap:bounds)}\n"
        "\\story(s,through:[a]){Text\\footnote{A note.}.}\n",
        3159, "A note"));
#define EDGE_LOREM \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation.\n\n"
    CHECK(refused_with(
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.6in)}\n"
        "\\page(p,width:5in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:1.3in,width:2in,height:0.6in,wrap:bounds)}\n"
        "\\page(q,width:5in,height:4in){\\frame(b,x:0.5in,y:0.5in,width:4in,height:3in)}\n"
        "\\story(s,through:[a,b]){" EDGE_LOREM EDGE_LOREM
        "\\group(anchor:top,width:1in,height:0.6in){\\tag}\n\n" EDGE_LOREM "End.}\n",
        3160, "\\group(anchor:top"));
#undef EDGE_LOREM
    /* Shaped frames (STATUS "Shaped frames"): a box option with `shape:`, at the option. */
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,width:2in,"
                       "shape:\\ellipse(width:2in,height:2in)){A.}}\n",
                       3134, "width:2in,shape"));
    /* A frame's vertical-align (STATUS "Frame alignment and growth"): a word it has not, other
     * than top in a shaped frame, and on a path (3135), at the value or the option; and other than
     * top where its lines cannot move, at its value (3165): beside a wrap, on the baseline grid,
     * with a spanning paragraph, and justified with a table or a drop cap. */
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
    /* Auto-size (`grow`, STATUS "Frame alignment and growth"): a wrap reaching the grown frame,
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
    /* Text on a path (STATUS "Text on a path"): a box option, an effect T1 does not set, a path
     * option without a path, a reach past the path, two subpaths, each where written (3135); a
     * strike in its text at the strike (3122). */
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
    /* An inline picture in a body row's cell, upright or turned, stands in its line; in a header
     * or footer row (repeated as text alone) or a caption it is refused at it. */
#define PICTURE "\\group(width:2mm,height:2mm){\\dot}"
#define DOT_ART "\\artwork(dot){\\rectangle(x:0in,y:0in,width:2mm,height:2mm)}\n"
    CHECK(composes(DOT_ART IN_STORY("\\table{\\row{A " PICTURE
                                    " | \\cell(rotation: 90deg){B " PICTURE "}}}\n")));
    CHECK(composes(DOT_ART IN_STORY("\\table(header-rows: 1){\\row{H | I}\n\\row{"
                                    "\\cell(rotation: 180deg){B " PICTURE "} | C}}\n")));
    CHECK(refuses_at(DOT_ART IN_STORY("\\table(header-rows: 1){\\row{H " PICTURE " | I}\n"
                                      "\\row{B | C}}\n"),
                     "\\group(width"));
    CHECK(refuses_at(DOT_ART IN_STORY("\\table(footer-rows: 1){\\row{B | C}\n\\row{"
                                      "\\cell(rotation: 90deg){F " PICTURE "} | I}}\n"),
                     "\\group(width"));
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
    CHECK(refused_with(QUARTER("", "){Many\\newline{}lines\\newline{}never\\newline{}fit\\newline{}"
                                   "across\\newline{}it"),
                       3155, "Many"));
    CHECK(composes(QUARTER("(min-height: 9mm)", "){Side")));
    /* A cell's paragraphs that neither open nor close it: beside a deeper first cell, a list's
     * items and the paragraph after them in a later cell, and a quarter turn's middle one. */
    CHECK(
        composes(IN_STORY("\\table{\\row{\\cell{a\n\nb\n\nc} | \\cell{One\n\nTwo\n\nThree}}}\n")));
    CHECK(composes(
        IN_STORY("\\table{\\row{a | \\cell{\\list{\\item{One}\n\\item{Two}}\n\nAfter}}}\n")));
    CHECK(composes(IN_STORY("\\table{\\row{\\cell(rotation: 90deg){Up\n\nMid\n\nTop} | b}}\n")));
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
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                       "){A \\strike{struck}.}}\n",
                       3122, "struck"));
    CHECK(refused_with("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                       "){A \\link(\"https://example.org\"){linked}.}}\n",
                       3122, "linked"));
    CHECK(refused_with("\\style(boxed, fill: (r: 200, g: 200, b: 200), inset: 1mm)\n"
                       "\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                       "){\\block(boxed){Boxed}}}\n",
                       3122, "Boxed"));
    CHECK(composes("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   ",path-side:bottom,path-start:0.5in){Along.}}\n"));
    CHECK(composes("\\page(p,width:4in,height:4in){\\frame(a,x:0.5in,y:0.5in,along:" ALONG_ARC
                   ",path-align:center,path-effect:gravity){Along.}}\n"));
#undef ALONG_ARC
    /* Not yet beside footnotes: refused at the object (problem 3096). */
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
                                          SIZE_MAX, &svg) == LITRYN_OK);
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
static bool refuses_at(const char *source, const char *at)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_report report;
    const litryn_result r = compose(source, &memory, &s, &report);
    const size_t want = (size_t)(strstr(source, at) - source);
    const bool located = r == LITRYN_OK && report.status != LITRYN_OK &&
                         report.document.has_origin && report.document.origin.start == want;
    if (!located)
    {
        fprintf(stderr, "expected refusal at %zu, got r=%d status=%d at %zu (%d): %s\n", want,
                (int)r, (int)report.status, report.document.origin.start,
                (int)report.document.has_origin, source);
    }
    litryn_editor_session_destroy(s);
    return located;
}

/* One checked figure-field write against a source's first figure: the edit applied, as text. */
static bool figure_write(const char *text, litryn_semantic_figure_field field, const char *value,
                         litryn_result expected, const char *written)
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
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(a, &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "images/27f45f710ae1d156.png", test_png_bytes,
                                           sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_result built = litryn_publishing_build_libraries(a, source, (litryn_source_id){7},
                                                                  authored, NULL, bank, &graph);
    litryn_library_bank_destroy(bank);
    CHECK(built == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
    const litryn_semantic_entry *figure = NULL;
    for (size_t i = 0; !figure && i < x->entries.length; ++i)
    {
        const litryn_semantic_entry *e = (const litryn_semantic_entry *)x->entries.data + i;
        figure = e->kind == LITRYN_SEMANTIC_FIGURE ? e : NULL;
    }
    CHECK(figure);
    char bytes[256];
    litryn_source_edit edit = {0};
    const litryn_result r =
        litryn_semantic_figure_plan(source, (litryn_source_id){7}, authored, figure, field, value,
                                    strlen(value), bytes, sizeof(bytes), &edit);
    bool ok = r == expected;
    if (ok && written)
    {
        char after[1024];
        const size_t length = strlen(text);
        CHECK(length + edit.insert_length < sizeof(after) &&
              edit.start + edit.delete_length <= length);
        memcpy(after, text, edit.start);
        memcpy(after + edit.start, edit.insert, edit.insert_length);
        memcpy(after + edit.start + edit.insert_length, text + edit.start + edit.delete_length,
               length - edit.start - edit.delete_length);
        after[length - edit.delete_length + edit.insert_length] = 0;
        ok = !strcmp(after, written);
        if (!ok)
        {
            fprintf(stderr, "wrote %s\nwanted %s\n", after, written);
        }
    }
    else if (!ok)
    {
        fprintf(stderr, "figure write r=%d: %s\n", (int)r, text);
    }
    litryn_publishing_destroy(graph.result);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    CHECK(memory.live_count == 0);
    return ok;
}

#define FIGURE_ART \
    "\\artwork(dot){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:1,g:2,b:3))}\n"
#define FIGURE_FILE "\"images/27f45f710ae1d156.png\""
/* An image picture: its group's box and fit, the image at its natural size inside. */
#define FIGURE_IMAGE(options, image) "\\group(width:1in,height:1in" options "){\\image(" image ")}"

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
    CHECK(refuses_at(IN_STORY("\\figure(f, resource:pic, width:1in, height:1in){"
                              "\\caption{C.}}\n"),
                     "resource:pic,"));
    /* The id and the picture's file are subjects, written first: their names are no options. */
    CHECK(refuses_at(IN_STORY("\\figure(id: f){" FIGURE_IMAGE("", FIGURE_FILE) "}\n"), "id: f"));
    CHECK(refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", "file: " FIGURE_FILE) "}\n"),
                     "file: "));
    /* A picture names its file: `resource:` is unknown there too. */
    CHECK(refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",resource:pic") "}\n"),
                     "resource:pic"));
    /* An image picture is fitted, aligned and clipped by its group, as any group does. */
    CHECK(composes(IN_STORY("\\figure(f){" FIGURE_IMAGE(",fit:contain", FIGURE_FILE) "}\n")));
    CHECK(composes(IN_STORY("\\figure(f){" FIGURE_IMAGE(
        ",fit:cover,content-align:top-left,clip:bounds,alt:\"A\"", FIGURE_FILE) "}\n")));
    CHECK(composes(
        IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",sha256:\"27f45f710ae1d"
                                                             "156a4710b694c25f2774f8475b8817d9d690"
                                                             "afe2716a81ab019\"") "}\n")));
    CHECK(
        refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE(",fit:fill", FIGURE_FILE) "}\n"), "fill"));
    CHECK(refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE(",content-align:top", FIGURE_FILE) "}\n"),
                     "top)"));
    CHECK(refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE(",clip:box", FIGURE_FILE) "}\n"), "box"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in,fit:contain){"
                                         "\\dot}}\n"),
                     "contain"));
    /* A bare image is its own picture, at its file's size or scaled in proportion by one length,
     * and so is a use of an artwork written directly, at its natural size, which takes its
     * alternative text alone; the figure owns its anchor (LANGUAGE_12 §5, §8). */
    CHECK(composes(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ")}\n")));
    CHECK(composes(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:1in,alt:\"A\")\n"
                            "\\caption{C.}}\n")));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\caption{C.}\n\\dot(alt:\"Dot\")}\n")));
    CHECK(composes(FIGURE_ART IN_STORY("\\figure(f){\\dot}\n")));
    CHECK(refuses_at(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:1in,height:1in)}\n"),
                     "1in)}"));
    CHECK(refuses_at(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",anchor:top)}\n"), "anchor:"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\dot(width:1in)}\n"), "width:1in)}"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\dot\\dot}\n"), "\\dot}"));
    /* Elsewhere in text a use written directly stands in its line, any other anchor refused at
     * it, and an unknown name is an unknown command there too. */
    CHECK(composes(FIGURE_ART IN_STORY("A \\dot B.\n")));
    /* It is no call: its story is indexed from source alone, never again by evaluation; a call
     * in its text is still one, and so is a command no artwork names. */
    CHECK(index_calls(FIGURE_ART IN_STORY("A \\dot B \\dot(alt:\"Dot\").\n"), false));
    CHECK(index_calls(FIGURE_ART IN_STORY("A \\dot B \\nosuch.\n"), true));
    CHECK(index_calls(FIGURE_ART IN_STORY("A \\dots B.\n"), true));
    /* A use is a leaf: what its body holds is no heading of the text. */
    CHECK(semantics(FIGURE_ART IN_STORY("\\heading{A}\n\nX \\dot{\\heading{B}} Y\n\n"
                                        "\\heading{C}\n"),
                    2, 0, NULL, NULL, NULL));
    CHECK(refuses_at(FIGURE_ART IN_STORY("A \\dot(anchor:top) B.\n"), "\\dot"));
    CHECK(refuses(IN_STORY("\\figure(f){\\nothing}\n")));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f, artwork:dot){\\group(width:1in,height:1in){"
                                         "\\dot}}\n"),
                     "artwork:"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f, alt:\"A\"){\\group(width:1in,height:1in){"
                                         "\\dot}}\n"),
                     "alt:"));
    /* No picture: the figure; a second picture or caption, text or another command: itself. */
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\caption{C.}}\n"), "\\figure"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}"
                                         "\\group(width:2in,height:1in){\\dot}}\n"),
                     "\\group(width:2in"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}"
                                         "\\caption{A.}\\caption{B.}}\n"),
                     "\\caption{B.}"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot} "
                                         "Words}\n"),
                     " Words"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}"
                                         "\\strong{x}}\n"),
                     "\\strong"));
    /* The picture's own options: unknown ones, and its box, both lengths or neither (LANGUAGE_12
     * §5: neither is its picture's natural size), refused at the one written. */
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in,opacity:50%){"
                                         "\\dot}}\n"),
                     "opacity"));
    CHECK(
        refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",x:1in") "}\n"), "x:1in"));
    CHECK(refuses_at(IN_STORY("\\figure(f){" FIGURE_IMAGE("", FIGURE_FILE ",width:1in") "}\n"),
                     "width:1in)"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in){\\dot}}\n"), "1in)"));
    CHECK(refuses_at(IN_STORY("\\figure(f){\\group(height:1in){\\image(" FIGURE_FILE ")}}\n"),
                     "1in)"));
    CHECK(refuses_at(IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\image}}\n"), "\\image"));
    CHECK(refuses_at(
        IN_STORY("\\figure(f){\\group(width:0in,height:1in){\\image(" FIGURE_FILE ")}}\n"), "0in"));
    /* What a picture names must be there: a missing file, or no path at all, refuses with the
     * graph, at the picture (test_shared_values). */
    CHECK(refuses(IN_STORY("\\figure(f){" FIGURE_IMAGE("", "\"images/gone.png\"") "}\n")));
    CHECK(refuses(IN_STORY("\\figure(f){" FIGURE_IMAGE("", "gone") "}\n")));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\gone}}\n"),
                     "\\gone"));
    /* A group holds exactly one use, written as the bare name. */
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){"
                                         "\\dot(x:1in)}}\n"),
                     "\\dot(x"));
    CHECK(refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){"
                                         "\\dot\\dot}}\n"),
                     "\\dot}"));
    CHECK(
        refuses_at(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){x}}\n"), "x}}"));

    /* The id is written on the figure, the size and alt on its picture. */
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure{\\group(width:1in,height:1in){\\dot}}"),
                       LITRYN_SEMANTIC_FIGURE_ID, "f", LITRYN_OK,
                       FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(numbering:none){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ID, "f", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,numbering:none){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in,alt:\"Old\"){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ALT, "New", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in,alt:\"New\"){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f){\\caption{C.}\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ALT, "A dot", LITRYN_OK,
        FIGURE_ART IN_STORY(
            "\\figure(f){\\caption{C.}\\group(alt:\"A dot\",width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        IN_STORY("\\figure(f){" FIGURE_IMAGE(",fit:contain", FIGURE_FILE) "}"),
        LITRYN_SEMANTIC_FIGURE_HEIGHT, "2in", LITRYN_OK,
        IN_STORY("\\figure(f){\\group(width:1in,height:2in,fit:contain){\\image(" FIGURE_FILE
                 ")}}")));
    /* A picture written directly: a use takes its alternative text after its name, in a new
     * option list or first in its own, and nothing else; a bare image one length at a time. */
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\dot\n\\caption{C.}}"),
                       LITRYN_SEMANTIC_FIGURE_ALT, "A dot", LITRYN_OK,
                       FIGURE_ART IN_STORY("\\figure(f){\\dot(alt:\"A dot\")\n\\caption{C.}}")));
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\dot(alt:\"Old\")}"),
                       LITRYN_SEMANTIC_FIGURE_ALT, "New", LITRYN_OK,
                       FIGURE_ART IN_STORY("\\figure(f){\\dot(alt:\"New\")}")));
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\dot}"), LITRYN_SEMANTIC_FIGURE_WIDTH,
                       "2in", LITRYN_ERROR_INVALID_ARGUMENT, NULL));
    CHECK(figure_write(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ")}"),
                       LITRYN_SEMANTIC_FIGURE_WIDTH, "2in", LITRYN_OK,
                       IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:2in)}")));
    CHECK(figure_write(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:2in)}"),
                       LITRYN_SEMANTIC_FIGURE_WIDTH, "3in", LITRYN_OK,
                       IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:3in)}")));
    CHECK(figure_write(IN_STORY("\\figure(f){\\image(" FIGURE_FILE ",width:2in)}"),
                       LITRYN_SEMANTIC_FIGURE_HEIGHT, "1in", LITRYN_ERROR_INVALID_ARGUMENT, NULL));
    /* Anchor and align are the figure's: after its id, or first. Only placed words are written. */
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ALIGN, "center", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,align:center){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure{\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ANCHOR, "above", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(anchor:above){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f,align:end){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ALIGN, "start", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,align:start){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ANCHOR, "top", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,anchor:top){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f,anchor:top){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ANCHOR, "bottom", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,anchor:bottom){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_ANCHOR, "outside", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,anchor:outside){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
                       LITRYN_SEMANTIC_FIGURE_ANCHOR, "inline", LITRYN_ERROR_INVALID_ARGUMENT,
                       NULL));
    /* A span is all or 2 to 16 columns (LANGUAGE_12 §5). */
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_SPAN, "all", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,span:all){\\group(width:1in,height:1in){\\dot}}")));
    CHECK(figure_write(
        FIGURE_ART IN_STORY("\\figure(f,span:all){\\group(width:1in,height:1in){\\dot}}"),
        LITRYN_SEMANTIC_FIGURE_SPAN, "16", LITRYN_OK,
        FIGURE_ART IN_STORY("\\figure(f,span:16){\\group(width:1in,height:1in){\\dot}}")));
    for (size_t k = 0; k < 4; ++k)
    {
        static const char *const wrong[] = {"1", "17", "", "two"};
        CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
                           LITRYN_SEMANTIC_FIGURE_SPAN, wrong[k], LITRYN_ERROR_INVALID_ARGUMENT,
                           NULL));
    }
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\group(width:1in,height:1in){\\dot}}"),
                       LITRYN_SEMANTIC_FIGURE_ALIGN, "left", LITRYN_ERROR_INVALID_ARGUMENT, NULL));
    /* Without a picture there is nothing to write them on. */
    CHECK(figure_write(FIGURE_ART IN_STORY("\\figure(f){\\caption{C.}}"),
                       LITRYN_SEMANTIC_FIGURE_WIDTH, "2in", LITRYN_ERROR_INVALID_ARGUMENT, NULL));

    /* A figure's picture is never a call: with nothing to run, no grant is needed. */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        static const char figured[] = FIGURE_ART IN_STORY(
            "A.\n\n\\figure(f){\\caption{Above.}\n\\group(width:1in,height:1in){\\dot}}\n");
        litryn_live_report report;
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 5, &policy, figured,
                                           sizeof(figured) - 1, &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_trusted(s) && litryn_editor_session_authorized(s));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_editor_session_destroy(s);
    }
    puts("PASS figure forms: picture and caption in either order, located refusals, field writes");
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 77, &policy, source,
                                       strlen(source), &s) == LITRYN_OK);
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
            {LITRYN_SEMANTIC_FIGURE_WIDTH, "2in", LITRYN_OK, "width:2in,"},
            {LITRYN_SEMANTIC_FIGURE_WIDTH, "0in", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_SEMANTIC_FIGURE_HEIGHT, "1in + 1in", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_SEMANTIC_FIGURE_ALT, "A \"quoted\" view", LITRYN_OK,
             /* The picture, its group, holds it. */
             "\\figure(fig){\\group(alt:\"A \\\"quoted\\\" view\",width"},
            {LITRYN_SEMANTIC_FIGURE_ID, "other", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
            {LITRYN_SEMANTIC_FIGURE_ALIGN, "center", LITRYN_OK, "\\figure(fig,align:center){"},
            {LITRYN_SEMANTIC_FIGURE_ANCHOR, "inline", LITRYN_ERROR_INVALID_ARGUMENT, NULL},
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
            /* The paper's colour and the slug (LANGUAGE_12 §5, §7). */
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
        /* A value longer than any field holds is refused, changing nothing. */
        static char longest[4097];
        memset(longest, 'a', sizeof(longest) - 1);
        const litryn_u64 before = litryn_editor_session_state(s).revision;
        litryn_editor_command set = {.sequence = ++sequence,
                                     .revision = before,
                                     .kind = LITRYN_EDITOR_DOCUMENT_IDENTITY,
                                     .furniture_field = 2,
                                     .text = longest,
                                     .length = sizeof(longest) - 1};
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
              receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == before);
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
            {LITRYN_EDITOR_PAGE_NUMBERING, "body", 0, 0, "roman", "numbering:roman"},
            {LITRYN_EDITOR_PAGE_NUMBERING, "plate", 1, 0, "5", "start:5"},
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
            snprintf(set.style.bytes, sizeof(set.style.bytes), "%s", cases[i].owner);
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
            snprintf(set.style.bytes, sizeof(set.style.bytes), "%s", refused[i].owner);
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
     * (LANGUAGE_12 §3): it is the page tree's one image, `#N` of this revision. */
    litryn_publishing_object_id art = {{0}};
    {
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision,
                                               &graph) == LITRYN_OK &&
              graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        for (size_t i = 0; i < view.node_count && !art.bytes[0]; ++i)
        {
            if (view.nodes[i].kind == LITRYN_PUBLISHING_NODE_IMAGE)
            {
                snprintf(art.bytes, sizeof(art.bytes), "#%zu", i);
            }
        }
        litryn_publishing_destroy(graph.result);
        CHECK(art.bytes[0]);
    }
    litryn_publishing_tree_request removal = {
        .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &art, .count = 1};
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
    /* A keep group that cannot end its region together moves as a whole. */
    static const char keep[] = "\\style(k,keep-with-next:true)\n"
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
                                      out) == LITRYN_OK);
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

/* One cascade (LANGUAGE_12 §6): a style sets properties only (3167); declarations share one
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
    CHECK(refuses_at(IN_STORY("\\link(\"https://a.b\", leading: 2pt){a}\n"), "leading"));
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

/* Counters (LANGUAGE_12 §8): each figure kind counts apart, labelled by its name or its style,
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
    /* A list of one kind's figures, each with its page. */
    CHECK(composes(KINDS "\\paginate(q){\\contents(\\figure(kind: plate), page-numbers: true)\n\n"
                         "\\contents(\\figure)}\n"));
    CHECK(refuses(KINDS "\\paginate(q){\\contents(\\figure(kind: plate), depth: 2)}\n"));
    /* A bulleted list's marker and the gap after it (LANGUAGE_12 §6), its own or its styles'. */
    CHECK(same_page("\\style(for: \\list, marker: \"\xE2\x80\x93\", marker-gap: 2mm)\n" IN_STORY(
                        "\\list{\\item{One}\\item{Two}}\n"),
                    IN_STORY("\\list(marker: \"\xE2\x80\x93\", marker-gap: 2mm){\\item{One}"
                             "\\item{Two}}\n")));
    CHECK(refused_with("\\style(for: \\list, marker: \"\")\n" IN_STORY("A\n"), 3172, "\"\")"));
    CHECK(refused_with("\\style(for: \\list, marker-gap: -1pt)\n" IN_STORY("A\n"), 3172, "-1pt"));
    puts("PASS counters: figure kinds, reset-at, lists of figures, markers");
    return true;
}

#undef PICTURE
#undef KINDS

#define CARD(body) "\\page(p,width:4in,height:4in){\n" body "}\n"
#define BOXED "fill:(r:200,g:220,b:240),stroke:(paint:(r:0,g:0,b:128),width:2pt),corner:4pt"

/* Object styles (LANGUAGE_12 §6): a frame's, a drawn shape's or a group's style gives what the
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
    CHECK(same_page(WRAPPED("\\style(w,wrap:jump)\n",
                            "\\frame(b,x:0.5in,y:3.6in,width:3in,height:0.3in,style:w){Text}\n"),
                    WRAPPED("", "\\frame(b,x:0.5in,y:3.6in,width:3in,height:0.3in){Text}\n")));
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
        "    c.figure({artwork='chart',width=(1*inch),height=(1*inch),\n"
        "              caption=c.caption({body=doc.text('Cap')})}),\n"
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
    litryn_editor_command set = {.sequence = ++sequence,
                                 .revision = before,
                                 .kind = LITRYN_EDITOR_NON_PRINTING,
                                 .composition_value = 2u};
    CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_state(s).revision > before);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    char copy[2048];
    CHECK(length < sizeof(copy));
    memcpy(copy, bytes, length);
    copy[length] = 0;
    CHECK(strstr(copy, "\\document(non-printing:[notes],layers: [art, notes]") != NULL ||
          strstr(copy, "non-printing:[notes]") != NULL);
    CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK && receipt.replayed);
    /* The reference into the notes layer is an issue at the reference; the heading there is
     * unnumbered, the one printed is 1. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
    CHECK(report.semantic_issue_count == 1 &&
          report.semantic_issues[0].kind == LITRYN_SEMANTIC_NON_PRINTING_TARGET);
    const char *ref = strstr(copy, "\\ref(hidden)");
    CHECK(ref && report.semantic_issues[0].origin.start <= (size_t)(ref - copy) + 5 &&
          (size_t)(ref - copy) <= report.semantic_issues[0].origin.start);
    /* The same set again is no edit; a layer that does not exist refuses. */
    const litryn_u64 written = litryn_editor_session_state(s).revision;
    litryn_editor_command again = {.sequence = ++sequence,
                                   .revision = written,
                                   .kind = LITRYN_EDITOR_NON_PRINTING,
                                   .composition_value = 2u};
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && litryn_editor_session_state(s).revision == written);
    again.sequence = ++sequence;
    again.composition_value = 4u;
    CHECK(litryn_editor_session_execute(s, &again, &receipt) == LITRYN_OK &&
          receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == written);
    /* None removes the field, and Undo twice restores the original bytes exactly. */
    again.sequence = ++sequence;
    again.composition_value = 0u;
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
 * artwork frame's text, one Undo step, exact replay, a changed payload under one sequence refused;
 * a missing artwork or frame, `\\body` text and a page count with heading options change nothing.
 */
static bool decoration_fields(void)
{
    static const char source[] =
        "\\document(decorations:(first:[folio],rest:[head,folio,shown]))\n"
        "\\artwork(head){\\frame(chapter,x:1in,y:0.2in,width:3in,height:0.3in){Head}\n"
        "\\frame(section,x:4in,y:0.2in,width:3in,height:0.3in){}}\n"
        "\\artwork(folio){\\frame(x:1in,y:10.4in,width:4in,height:0.3in){Page \\page-number of }}\n"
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
        {"folio", "", 1, 0, 0, 0, "{Page \\page-number of \\page-count}"},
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
        snprintf(set.style.bytes, sizeof(set.style.bytes), "%s", cases[i].artwork);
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
        {"nowhere", "", 0, 1, 0, 0}, {"head", "nothing", 0, 1, 0, 0}, {"shown", "", 0, 1, 0, 0},
        {"folio", "", 1, 1, 0, 0},   {"head", "", 0, 7, 0, 0},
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
        snprintf(set.style.bytes, sizeof(set.style.bytes), "%s", refused[i].artwork);
        CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
              receipt.status != LITRYN_OK && litryn_editor_session_state(s).revision == before);
    }
    litryn_editor_session_destroy(s);
    puts("PASS a running head and the page count are written into an artwork frame's text");
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    CHECK(session_fonts(&fonts));
    CHECK(outline_and_rename());
    CHECK(non_printing_layers());
    CHECK(subjects());
    CHECK(generated_structure_is_read_only());
    CHECK(generated_contents());
    CHECK(notes());
    CHECK(placement_acceptance());
    CHECK(figure_forms());
    CHECK(layout_explanations());
    CHECK(style_states());
    CHECK(style_cascade());
    CHECK(object_styles());
    CHECK(counters());
    CHECK(decoration_fields());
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
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 1, &policy, plain,
                                           sizeof(plain) - 1, &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_trusted(s) && litryn_editor_session_authorized(s));
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_session_destroy(s);
        CHECK(litryn_editor_session_create(test_allocator_make(&memory), 2, &policy, lua,
                                           sizeof(lua) - 1, &s) == LITRYN_OK);
        CHECK(!litryn_editor_session_authorized(s));
        /* Untrusted it renders, each Lua call a needs-trust stand-in (LANGUAGE_12 §9a). */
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
            CHECK(litryn_editor_session_create(test_allocator_make(&memory), 3, &policy,
                                               commands[i].source, strlen(commands[i].source),
                                               &s) == LITRYN_OK);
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
    /* Counter options (LANGUAGE_12 §8): numbering by style or format, through a `for:` style or a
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
        /* Text takes any colour value (LANGUAGE_12 §5); a colour it cannot read is refused. */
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
            snprintf(set.style.bytes, sizeof(set.style.bytes), "%s", "#0");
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
            snprintf(set.style.bytes, sizeof(set.style.bytes), "%s", "#0");
            CHECK(litryn_editor_session_execute(session, &set, &receipt) == LITRYN_OK &&
                  receipt.status != LITRYN_OK);
            litryn_editor_session_destroy(session);
        }
        /* `numbered:` is no option; a format reads only its placeholders. */
        CHECK(refuses(IN_STORY("\\heading(numbered: true){A}\n")));
        CHECK(refuses(IN_STORY("\\heading(numbering: \"{x}\"){A}\n")));
        CHECK(refuses(IN_STORY("\\heading(numbering: greek){A}\n")));
        CHECK(refuses(IN_STORY("\\heading(start: 0){A}\n")));
        CHECK(!composes("\\style(for: \\heading(level: 1), numbering: \"{n\")\n" IN_STORY("A\n")));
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
    /* Items count from start, per list. */
    CHECK(semantics(
        IN_STORY("\\list(kind: numbered, start:3){\\item{A}\\item{B}}\n\\list{\\item{C}}\n"), 3, 0,
        NULL, NULL, NULL));
    /* Receiving contexts refuse with the construct located, never silently. */
    CHECK(refuses(IN_STORY("\\item{Outside a list.}\n")));
    CHECK(refuses(IN_STORY("\\caption{Outside a figure.}\n")));
    /* A list stands inside a paragraph, which goes on after it (LANGUAGE_12 §12). */
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report;
        CHECK(compose(IN_STORY("Inline \\list{\\item{A}} in prose.\n"), &memory, &s, &report) ==
                  LITRYN_OK &&
              report.status == LITRYN_OK);
        litryn_editor_session_destroy(s);
    }
    CHECK(refuses(IN_STORY("Inline \\contents(\\heading) in prose.\n")));
    CHECK(refuses(IN_STORY("\\strong{\\list{\\item{A}}}\n")));
    CHECK(refuses(IN_STORY("\\list{Plain text is not an item.}\n")));
    CHECK(refuses(IN_STORY("\\list{\\item{\\heading(level:1){No heading in an item.}}}\n")));
    CHECK(refuses(IN_STORY("\\list(start:-1){\\item{A}}\n")));
    CHECK(refuses(IN_STORY("\\ref\n")));
    CHECK(refuses(IN_STORY("\\ref(\"string\")\n")));
    /* A heading kind is read on a page and has no page of its own to show. */
    CHECK(refuses(IN_STORY("\\ref(\\heading,show:page)\n")));
    /* A running head is read after layout (LANGUAGE_12 §8): in a text owner it would make
     * pagination depend on its own result, refused where it stands until it settles like a page
     * reference. Repeated text admits it. The page fields settle in a text owner's text. */
    CHECK(refuses_at(IN_STORY("\\heading(level: 1){A}\n\nSee \\ref(\\heading(level: 1)).\n"),
                     "\\heading(level: 1))"));
    CHECK(refuses_at(IN_STORY("See \\ref(\\heading, show: title).\n"), "\\heading, show"));
    CHECK(refuses_at("\\page(p,width:4in,height:4in){\\frame(c,x:1in,y:1in,width:2in,height:1in){"
                     "\\ref(\\heading(level: 1), show: title)}}\n",
                     "\\heading(level: 1), show"));
    CHECK(composes(IN_STORY("Of \\page-count{} pages.\n")));
    /* Any command that takes no body may end its name with an empty {} (LANGUAGE_12 §12); any
     * other group after one is a syntax problem. */
    CHECK(composes(IN_STORY("\\heading(t){T}\n\nSee \\ref(t){}s.\n")));
    CHECK(composes(IN_STORY("\\contents{}\n\n\\heading{T}\n")));
    CHECK(composes(IN_STORY("A\\endnote{N}.\n\n\\endnotes{}\n")));
    CHECK(refuses(IN_STORY("\\heading(t){T}\n\nSee \\ref(t){s}.\n")));
    CHECK(refuses(IN_STORY("A\\endnote{N}.\n\n\\endnotes{N}\n")));
    CHECK(composes(DECORATED("\\ref(\\heading(level: 1), show: title)")));
    CHECK(composes(DECORATED("\\ref(\\heading, which: last, show: label)")));
    CHECK(
        composes(DECORATED("\\ref(\\heading(level: 2), which: first, from: main, show: number)")));
    CHECK(composes(DECORATED("\\page-number{} of \\page-count{}")));
    CHECK(refuses_at(DECORATED("\\ref(\\heading(level: 7))"), "7))"));
    CHECK(refuses_at(DECORATED("\\ref(\\heading(kind: one))"), "kind"));
    CHECK(refuses_at(DECORATED("\\ref(\\figure)"), "\\figure"));
    CHECK(refuses_at(DECORATED("\\ref(\\heading, which: middle)"), "middle"));
    CHECK(refuses_at(DECORATED("\\ref(\\heading, from: nowhere)"), "nowhere"));
    CHECK(refuses_at(DECORATED("\\ref(\\heading, show: page)"), "page)"));
    CHECK(refuses_at(IN_STORY("\\heading(t, level: 1){T}\n\n\\ref(t, which: first)\n"), "first"));
    CHECK(refuses_at(IN_STORY("\\heading(t, level: 1){T}\n\n\\ref(t, from: main)\n"), "main)\n"));
    CHECK(composes(IN_STORY("\\heading(t, level: 1){T}\n\n\\ref(t, show: label)\n")));
    CHECK(refuses(IN_STORY("\\link{No target.}\n")));
    CHECK(refuses(IN_STORY("\\link(\"a\",to:b){Both.}\n")));
    CHECK(composes(IN_STORY("Page \\page-number{}.\n")));
    CHECK(refuses(IN_STORY("\\figure{}\n")));
    CHECK(refuses(IN_STORY("\\figure{" FIGURE_IMAGE("", "\"images/absent.png\"") "}\n")));
    CHECK(refuses(IN_STORY("\\heading(level:7){Bad level.}\n")));
    puts("PASS native semantic vocabulary");
    return 0;
}
