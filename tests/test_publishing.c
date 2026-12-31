#include "chunk_driver.h"
#include "graph_problems.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "png_fixture.h"
#include "publishing.h"
#include "publishing_internal.h"
#include "resource_digest.h"
#include "semantic_labels.h"
#include "test.h"
#include <stdlib.h>
#include <string.h>

/* A graphic's rare parts, read through its view (litryn_publishing_graphic_parts). */
#define GRAPHIC_PARTS(view, g) litryn_publishing_graphic_parts(&(view), (g))

/* Whether `actual` reads `expected`, naming both when it does not. */
static bool same(const char *actual, const char *expected)
{
    if (strcmp(actual, expected))
    {
        fprintf(stderr, "edited:\n%s\nexpected:\n%s\n", actual, expected);
        return false;
    }
    return true;
}

/* Whether `text` holds `needle`, naming both when it does not. */
static bool holds(const char *text, const char *needle)
{
    if (!strstr(text, needle))
    {
        fprintf(stderr, "expected [%s] in:\n%s\n", needle, text);
        return false;
    }
    return true;
}

static const char document[] =
    "\357\273\277-- exact preamble\r\n"
    "\r\n"
    "\r\n"
    "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(f1,x:1in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(f2,x:4in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\r\n"
    "\\story(lede,through:[f1,f2],){\\block(composer:line){A \\strong{story}.}}\r\n"
    " \\story(unplaced,through:[],){}\r\n"
    "\r\n"
    "\r\n"
    "\r\n";

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static bool prepare_bytes(fixture *f, const char *text, size_t length)
{
    litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_source_create(a, text, length, &f->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f->source, f->syntax, (litryn_source_id){91},
                                     &f->authored) == LITRYN_OK);
    return true;
}

static bool prepare(fixture *f, const char *text)
{
    return prepare_bytes(f, text, strlen(text));
}

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

/* A checked page tree action on one subject, planned or planned and applied. */
static bool tree_plan(const litryn_publishing *p, const litryn_source *source, litryn_u64 revision,
                      litryn_publishing_tree_action_kind action, const char *subject,
                      litryn_publishing_arrange_plan *plan)
{
    const litryn_publishing_tree_request request = {.action = action, .ids = &subject, .count = 1};
    litryn_publishing_tree_refusal refusal;
    return litryn_publishing_tree_action(litryn_allocator_system(), p, source,
                                         (litryn_source_id){91}, revision, &request, plan,
                                         &refusal) == LITRYN_OK;
}

static bool tree_apply(const litryn_publishing *p, litryn_source *source, litryn_u64 revision,
                       litryn_publishing_tree_action_kind action, const char *subject)
{
    litryn_publishing_arrange_plan plan;
    if (!tree_plan(p, source, revision, action, subject, &plan))
    {
        return false;
    }
    const bool applied =
        litryn_source_apply(source, revision, plan.edits.data, plan.edits.length) == LITRYN_OK;
    litryn_publishing_arrange_plan_destroy(&plan);
    return applied;
}

/* Move one node to the front or back of its siblings under a chosen allocator and identity. */
static litryn_result arrange(litryn_allocator allocator, const litryn_publishing *p,
                             const litryn_source *source, litryn_u64 id, litryn_u64 revision,
                             const char *subject, bool front, litryn_publishing_arrange_plan *plan)
{
    const litryn_publishing_tree_request request = {.action = front ? LITRYN_PUBLISHING_TREE_FRONT
                                                                    : LITRYN_PUBLISHING_TREE_BACK,
                                                    .ids = &subject,
                                                    .count = 1};
    litryn_publishing_tree_refusal refusal;
    return litryn_publishing_tree_action(allocator, p, source, (litryn_source_id){id}, revision,
                                         &request, plan, &refusal);
}

/* `status`, with `r` reported as its first problem's refusal where problems stand in. */
static litryn_result built(litryn_result status, litryn_publishing_report *r)
{
    graph_first_problem(r);
    return status;
}

/* The graph of a source, in a project holding every file under images/ it names, each the five
 * bytes "bytes" (sha256 277089d9…). */
static bool build_files(litryn_allocator allocator, const fixture *f, const char *text,
                        const litryn_publishing_occurrences *occurrences,
                        litryn_publishing_report *r, litryn_result *status)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    for (const char *at = strstr(text, "\"images/"); at; at = strstr(at + 1, "\"images/"))
    {
        char file[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
        const char *end = strchr(at + 1, '"');
        CHECK(end && (size_t)(end - at - 1) < sizeof(file));
        memcpy(file, at + 1, (size_t)(end - at - 1));
        file[end - at - 1] = 0;
        unsigned char png[PNG_FIXTURE_BYTES];
        const size_t length = png_fixture(8, 6, 0, 0, 2, png);
        CHECK(litryn_library_bank_supply_asset(bank, file, png, length) == LITRYN_OK);
    }
    *status = litryn_publishing_build_libraries(allocator, f->source, (litryn_source_id){91},
                                                f->authored, occurrences, bank, r);
    litryn_library_bank_destroy(bank);
    graph_first_problem(r);
    return true;
}

static bool build_named_files(const fixture *f, const char *text, litryn_publishing_report *r)
{
    litryn_result status;
    CHECK(build_files(litryn_allocator_system(), f, text, NULL, r, &status));
    CHECK(status == LITRYN_OK);
    return true;
}

static bool outcome(const char *text, litryn_publishing_outcome expected)
{
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(build_named_files(&f, text, &r));
    if (r.outcome != expected)
    {
        fprintf(stderr, "publishing outcome %u expected %u at %zu: %s\n", (unsigned)r.outcome,
                (unsigned)expected, r.origin.start, text);
    }
    CHECK(r.outcome == expected);
    CHECK((r.result != NULL) == (expected == LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool replacement(const char *from, const char *to, litryn_publishing_outcome expected)
{
    char text[2048];
    const char *p = strstr(document, from);
    CHECK(p);
    size_t prefix = (size_t)(p - document);
    CHECK(prefix + strlen(to) + strlen(p + strlen(from)) < sizeof(text));
    memcpy(text, document, prefix);
    strcpy(text + prefix, to);
    strcpy(text + prefix + strlen(to), p + strlen(from));
    return outcome(text, expected);
}

/* Exercise the batch owner with a single field; this adapter has no eligibility
 * or source logic and keeps the single-field failure-output witnesses concise. */
static litryn_result frame_length(const litryn_publishing *p, const litryn_source *source,
                                  litryn_source_id id, litryn_u64 revision, const char *object,
                                  litryn_publishing_frame_field field, litryn_quantity_length value,
                                  char *bytes, size_t capacity, litryn_source_edit *out)
{
    litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS] = {0};
    values[field] = value;
    litryn_publishing_geometry_plan plan;
    litryn_result result =
        litryn_publishing_frame_geometry(p, source, id, revision, object, 1u << field, values,
                                         bytes, capacity, &plan, LITRYN_FORM_EXACT);
    if (result == LITRYN_OK)
    {
        *out = plan.count ? plan.edits[0] : (litryn_source_edit){0};
    }
    return result;
}

static bool combined_geometry(void)
{
    const char text[] =
        "\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\frame(f,inset:1in,height:8in,width:3in,x:1in,y:1in,gutter:0in,columns:1)\n"
        "}\n"
        "\n"
        "\\story(s,through:[f],){Text.}\n"
        "\n"
        "\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS] = {0};
    values[LITRYN_PUBLISHING_WIDTH] =
        (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
    values[LITRYN_PUBLISHING_INSET] =
        (litryn_quantity_length){.absolute = {1, 2, false}, .em = {0, 1, false}};
    char bytes[128];
    memset(bytes, '!', sizeof(bytes));
    litryn_publishing_geometry_plan plan = {.count = 99}, sentinel = plan;
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           1u << LITRYN_PUBLISHING_WIDTH, values, bytes,
                                           sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    /* Typed in inches (bits 8 to 15), so written in them. */
    const unsigned fields = (1u << LITRYN_PUBLISHING_WIDTH) | (1u << LITRYN_PUBLISHING_INSET) |
                            (LITRYN_PUBLISHING_UNIT_IN << 8);
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields | (LITRYN_PUBLISHING_UNIT_COUNT << 8), values,
                                           bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, 7, &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    /* Exactly "0.5in" plus "2in": one byte short refuses, the exact size succeeds. */
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, 8, &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_OK);
    plan = sentinel;
    memset(bytes, '!', sizeof(bytes));
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_OK);
    CHECK(plan.count == 2 && plan.edits[0].start < plan.edits[1].start &&
          plan.edits[0].start == (size_t)(strstr(text, "inset:1in") - text) + 6 &&
          plan.edits[1].start == (size_t)(strstr(text, "width:3in") - text) + 6 &&
          plan.edits[0].delete_length == 3 && plan.edits[1].delete_length == 3 &&
          plan.edits[0].insert_length == 5 && plan.edits[1].insert_length == 3 &&
          !memcmp(plan.edits[0].insert, "0.5in", 5) && !memcmp(plan.edits[1].insert, "2in", 3));
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    char changed[1024];
    size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(changed));
    CHECK(litryn_source_copy(f.source, 2, 0, length, changed) == LITRYN_OK);
    changed[length] = 0;
    CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&report);
    destroy(&f);

    char commented[1024];
    size_t prefix = (size_t)(strstr(text, "inset:1in") - text) + 6;
    memcpy(commented, text, prefix);
    strcpy(commented + prefix, "(1in +\n-- keep\n0in)");
    strcat(commented, text + prefix + 3);
    f = (fixture){0};
    CHECK(prepare(&f, commented));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    plan = sentinel;
    memset(bytes, '!', sizeof(bytes));
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

static bool threading(void)
{
    fixture f = {0}, other = {0};
    CHECK(prepare(&f, document) && prepare(&other, document));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    char bytes[128];
    memset(bytes, '!', sizeof(bytes));
    litryn_publishing_thread_plan plan = {.count = 99}, sentinel = plan;
    const char *const order[] = {"f2", "f1"};
    const char *const duplicate[] = {"f1", "f1"};
    const char *const unknown[] = {"f2", "missing"};
    /* A long name no frame has is an unknown frame like any other. */
    char unknown_name[200];
    memset(unknown_name, 'x', sizeof(unknown_name) - 1);
    unknown_name[sizeof(unknown_name) - 1] = 0;
    const char *const unknown_long[] = {"f2", unknown_name};
    CHECK(litryn_publishing_thread(report.result, other.source, (litryn_source_id){91}, 1, "lede",
                                   order, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){92}, 1, "lede",
                                   order, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 2, "lede",
                                   order, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    const char *const *invalid[] = {duplicate, unknown, unknown_long};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                       invalid[i], 2, bytes, sizeof(bytes),
                                       &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   order, 1, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "unplaced",
                                   order, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "missing",
                                   order, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* A count other than the story's frames refuses before the order is read. */
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   order, 513, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   order, 2, bytes, 5, &plan) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "unplaced",
                                   NULL, 0, bytes, 0, &plan) == LITRYN_OK &&
          !plan.count && bytes[0] == '!');
    const char *const original[] = {"f1", "f2"};
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   original, 2, bytes, 0, &plan) == LITRYN_OK &&
          !plan.count && bytes[0] == '!');
    litryn_publishing_thread_plan_destroy(&plan);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   order, 2, bytes, sizeof(bytes), &plan) == LITRYN_OK);
    /* One edit: the story's list, reordered. */
    const size_t list = (size_t)(strstr(document, "[f1,f2]") - document);
    CHECK(plan.count == 1 && plan.edits[0].start == list && plan.edits[0].delete_length == 7 &&
          plan.edits[0].insert_length == 7 && !memcmp(plan.edits[0].insert, "[f2,f1]", 7));
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    char changed[sizeof(document)];
    CHECK(litryn_source_length(f.source) == sizeof(document) - 1);
    CHECK(litryn_source_copy(f.source, 2, 0, sizeof(document) - 1, changed) == LITRYN_OK);
    changed[sizeof(document) - 1] = 0;
    CHECK(!memcmp(document, changed, list) && !memcmp(changed + list, "[f2,f1]", 7) &&
          !strcmp(document + list + 7, changed + list + 7));
    CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
    litryn_publishing_thread_plan_destroy(&plan);
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 2, "lede",
                                   order, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    destroy(&other);
    /* Same count, real frame, wrong story: not merely an unresolved ID. */
    char foreign[2048];
    const char *end = strstr(strstr(document, "\\frame(f2,"), ")") + 1;
    size_t prefix = (size_t)(end - document);
    memcpy(foreign, document, prefix);
    strcpy(foreign + prefix,
           "\r\n"
           "  \\frame(elsewhere,x:0in,y:0in,width:1in,height:1in,inset:0in,gutter:0in,columns:1)");
    strcat(foreign, end);
    /* Another story names it. */
    char *unplaced = strstr(foreign, "unplaced,through:[]");
    CHECK(unplaced);
    memmove(unplaced + 19 + 9, unplaced + 19, strlen(unplaced + 19) + 1);
    memcpy(unplaced + 18, "elsewhere]", 10);
    f = (fixture){0};
    CHECK(prepare(&f, foreign));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    const char *const wrong_story[] = {"f1", "elsewhere"};
    plan = sentinel;
    memset(bytes, '!', sizeof(bytes));
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   wrong_story, 2, bytes, sizeof(bytes),
                                   &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

/* A thread past the former 512-frame ceiling (DEVELOPMENT "No artificial limits"), reversed:
 * source-record order is deliberately not thread order. Every next value has an independently
 * calculated expected ID. */
enum
{
    THREAD_FRAMES = 600
};

static bool thread_many_frames(void)
{
    static char text[100000];
    int prefix = snprintf(text, sizeof(text), "\\page(p,width:8in,height:10in){\n");
    CHECK(prefix > 0 && (size_t)prefix < sizeof(text));
    size_t used = (size_t)prefix;
    static char names[THREAD_FRAMES][16];
    const char *order[THREAD_FRAMES];
    for (size_t i = 0; i < THREAD_FRAMES; ++i)
    {
        int n = snprintf(text + used, sizeof(text) - used,
                         "  \\frame(f%zu,x:0in,y:0in,width:1in,height:1in)\n", i);
        CHECK(n > 0 && (size_t)n < sizeof(text) - used);
        used += (size_t)n;
        CHECK(snprintf(names[i], sizeof(names[i]), "f%zu", THREAD_FRAMES - 1 - i) > 0);
        order[i] = names[i];
    }
    /* The story lists them in source order; the thread action reverses its list. */
    int n = snprintf(text + used, sizeof(text) - used, "}\n\\story(s,through:[");
    CHECK(n > 0 && (size_t)n < sizeof(text) - used);
    used += (size_t)n;
    static char expected[THREAD_FRAMES * 8];
    size_t want = 0;
    expected[want++] = '[';
    for (size_t i = 0; i < THREAD_FRAMES; ++i)
    {
        n = snprintf(text + used, sizeof(text) - used, "%sf%zu", i ? "," : "", i);
        CHECK(n > 0 && (size_t)n < sizeof(text) - used);
        used += (size_t)n;
        n = snprintf(expected + want, sizeof(expected) - want, "%sf%zu", i ? "," : "",
                     THREAD_FRAMES - 1 - i);
        CHECK(n > 0 && (size_t)n < sizeof(expected) - want);
        want += (size_t)n;
    }
    expected[want++] = ']';
    CHECK(snprintf(text + used, sizeof(text) - used, "]){Keep.}\n") > 0);
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_publishing_thread_plan plan;
    static char bytes[THREAD_FRAMES * 16];
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "s", order,
                                   THREAD_FRAMES, bytes, sizeof(bytes), &plan) == LITRYN_OK);
    CHECK(plan.count == 1 && plan.edits[0].insert_length == want &&
          !memcmp(plan.edits[0].insert, expected, want));
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(text));
    CHECK(litryn_source_copy(f.source, 2, 0, length, text) == LITRYN_OK);
    text[length] = 0;
    CHECK(outcome(text, LITRYN_PUBLISHING_READY));
    litryn_publishing_thread_plan_destroy(&plan);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

static litryn_publishing_frame_create create_request(void)
{
    litryn_publishing_frame_create request = {
        .id = "new-frame", .page = "p1", .story = "lede", .after = "f1", .columns = 1};
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        request.lengths[i] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
    request.lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator = 2;
    request.lengths[LITRYN_PUBLISHING_HEIGHT].absolute.numerator = 3;
    return request;
}

/* A frame added to a story whose one frame is named alone, after it or first: the list gains its
 * brackets around both (LANGUAGE "Values"), and removing the frame again leaves the one alone. */
static bool create_frame_beside_one_alone(void)
{
    static const char *const after[] = {"f1", ""};
    static const char *const joined[] = {"through: [f1, new-frame]", "through: [new-frame, f1]"};
    for (size_t k = 0; k < 2; ++k)
    {
        const char alone[] = "\\page(p1, width: 8in, height: 10in){\n"
                             "  \\frame(f1, width: 2in, height: 2in)\n"
                             "}\n"
                             "\\story(lede, through: f1){Text.}\n";
        fixture f = {0};
        CHECK(prepare(&f, alone));
        litryn_publishing_report report;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &report) == LITRYN_OK &&
              report.result);
        litryn_publishing_frame_create request = create_request();
        request.after = after[k];
        litryn_publishing_frame_plan plan;
        char bytes[1152], changed[2048];
        CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                             &request, bytes, sizeof(bytes), &plan,
                                             true) == LITRYN_OK);
        CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        size_t length = litryn_source_length(f.source);
        CHECK(length < sizeof(changed));
        CHECK(litryn_source_copy(f.source, 2, 0, length, changed) == LITRYN_OK);
        changed[length] = 0;
        CHECK(strstr(changed, joined[k]));
        CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
        litryn_publishing_report_destroy(&report);
        destroy(&f);
        f = (fixture){0};
        CHECK(prepare(&f, changed));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &report) == LITRYN_OK &&
              report.result);
        CHECK(tree_apply(report.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, "new-frame"));
        length = litryn_source_length(f.source);
        CHECK(length < sizeof(changed));
        CHECK(litryn_source_copy(f.source, 2, 0, length, changed) == LITRYN_OK);
        changed[length] = 0;
        CHECK(strstr(changed, "\\story(lede, through: f1){Text.}"));
        litryn_publishing_report_destroy(&report);
        destroy(&f);
    }
    return true;
}

static bool frame_records(void)
{
    fixture f = {0};
    CHECK(prepare(&f, document));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_publishing_frame_create request = create_request();
    char bytes[1152];
    memset(bytes, '!', sizeof(bytes));
    litryn_publishing_frame_plan plan = {.count = 99}, sentinel = plan;
    litryn_publishing_frame_plan oversized = {0};
    oversized.count = sizeof(oversized.edits) / sizeof(*oversized.edits) + 1;
    CHECK(litryn_publish_frame_plan_finish(report.result, oversized, bytes, sizeof(bytes), &plan) ==
          LITRYN_ERROR_LIMIT);
    CHECK(plan.count == sentinel.count && bytes[0] == '!');
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, 1, &plan, true) == LITRYN_ERROR_LIMIT);
    const char *bad_ids[] = {"none", "true", "false", "f1", "x.y", "a--b", "9a"};
    for (size_t i = 0; i < sizeof(bad_ids) / sizeof(bad_ids[0]); ++i)
    {
        request.id = bad_ids[i];
        CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                             &request, bytes, sizeof(bytes), &plan,
                                             true) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    request = create_request();
    request.lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator = 0;
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &plan,
                                         true) == LITRYN_ERROR_INVALID_ARGUMENT);
    request = create_request();
    request.story = "unplaced"; /* Real but different from after's story. */
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &plan,
                                         true) == LITRYN_ERROR_INVALID_ARGUMENT);
    request.story = NULL; /* A new story has no predecessor. */
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &plan,
                                         true) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* A stale revision refuses a delete too, and nothing above wrote the plan or storage. */
    CHECK(!tree_apply(report.result, f.source, 2, LITRYN_PUBLISHING_TREE_DELETE, "f1"));
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    request = create_request();
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &plan, true) == LITRYN_OK);
    /* Zero x and y, zero inset, zero gutter and one column are what a frame takes without them
     * and stay absent. The record is the last child of its page's body, on its own line above the
     * closing brace. */
    const char record[] = "  \\frame(new-frame,width:144pt,height:216pt)\r\n";
    /* The record goes into the page; the story's list names it after f1, as asked. */
    CHECK(plan.count == 2 && !plan.edits[0].delete_length &&
          plan.edits[0].start == (size_t)(strstr(document, "}\r\n") - document) &&
          plan.edits[0].insert_length == sizeof(record) - 1 &&
          !memcmp(plan.edits[0].insert, record, sizeof(record) - 1));
    CHECK(!plan.edits[1].delete_length &&
          plan.edits[1].start == (size_t)(strstr(document, "[f1,") - document) + 3 &&
          plan.edits[1].insert_length == 10 && !memcmp(plan.edits[1].insert, ",new-frame", 10));
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    char updated[4096];
    size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(updated));
    CHECK(litryn_source_copy(f.source, 2, 0, length, updated) == LITRYN_OK);
    updated[length] = 0;
    CHECK(length == strlen(document) + sizeof(record) - 1 + 10 &&
          strstr(updated, "through:[f1,new-frame,f2]") && strstr(updated, record));
    CHECK(outcome(updated, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

static bool create_empty_frame(void)
{
    const char empty[] = "\r\n"
                         "\\page(p1,width:8in,height:10in,bleed:0in)\r\n"
                         "\r\n"
                         "\\story(lede,through:[],){Unplaced.}\r\n"
                         "\r\n"
                         "-- keep\r\n";
    fixture f = {0};
    CHECK(prepare(&f, empty));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_publishing_frame_create request = create_request();
    request.after = "";
    litryn_publishing_frame_plan plan;
    char bytes[1152], changed[2048];
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &plan, true) == LITRYN_OK);
    /* A page written without a body gains braces holding the record, directly after it; the
     * story's empty list becomes the frame's name alone. */
    CHECK(plan.count == 2 && plan.edits[1].insert_length == strlen("new-frame") &&
          !memcmp(plan.edits[1].insert, "new-frame", strlen("new-frame")) &&
          !plan.edits[0].delete_length &&
          plan.edits[0].start == (size_t)(strstr(empty, ")\r\n") - empty) + 1 &&
          !memcmp(plan.edits[0].insert, "{\r\n  \\frame(", 12));
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(changed));
    CHECK(litryn_source_copy(f.source, 2, 0, length, changed) == LITRYN_OK);
    changed[length] = 0;
    CHECK(strstr(changed, "\\story(lede,through:new-frame,){"));
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    f = (fixture){0};
    CHECK(prepare(&f, changed));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK && view.frame_count == 1 &&
          view.stories[0].first_frame == 0 &&
          litryn_publishing_frame_at(view.order, 0).next == SIZE_MAX);
    CHECK(tree_apply(report.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, "new-frame"));
    /* Deleting it removes exactly its line; the page keeps the body it now has. */
    const char emptied[] = "\r\n"
                           "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                           "}\r\n"
                           "\r\n"
                           "\\story(lede,through:[],){Unplaced.}\r\n"
                           "\r\n"
                           "-- keep\r\n";
    CHECK(litryn_source_length(f.source) == sizeof(emptied) - 1);
    CHECK(litryn_source_copy(f.source, 2, 0, sizeof(emptied) - 1, changed) == LITRYN_OK &&
          !memcmp(changed, emptied, sizeof(emptied) - 1));
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

static bool delete_records(void)
{
    /* The story's list is filled in: both frames, then the one each deletion leaves, alone. */
    const char *heads[] = {
        "\\story(s,through:",
        "\\artwork(base){\\frame(header,x:0in,y:0in,width:1in,height:1in){Repeated}}\r\n"
        "\\story(s,through:"};
    const char *rests[] = {"){Exact -- comment\r\n"
                           "text.}\r\n"
                           "\\page(p,width:8in,height:10in){\r\n",
                           "){Exact -- comment\r\n"
                           "text.}\r\n"
                           "\\page(p,width:8in,height:10in,decorations:[base]){\r\n"};
    /* The body's close follows on its own line, on the declaration's own line, and, as the
     * very end of the source with no line ending after it, in each of those two places. */
    const char *const tails[] = {"\r\n", "\r\n-- tail\r\n", "", "\r\n", ""};
    const char *const suffixes[] = {"}\r\n-- after the body\r\n", "}\r\n-- after the body\r\n",
                                    "}\r\n-- after the body\r\n", "}", "}"};
    const char a[] = "\\frame(a,x:0in,y:0in,width:1in,height:1in,inset:0in,gutter:0in,columns:1)";
    const char b[] = "\\frame(b,x:0in,y:0in,width:1in,height:1in,inset:0in,gutter:0in,columns:1)";
    /* A block comment holding delimiters, a trailing comment, the body's closing brace or the
     * source end, and deletion of either declaration: each removes exactly its line. */
    for (size_t variant = 0; variant < 2; ++variant)
    {
        char prefix[512], left_a[512], left_b[512], none[512];
        CHECK(snprintf(prefix, sizeof(prefix), "%s[a,b]%s", heads[variant], rests[variant]) > 0 &&
              snprintf(left_a, sizeof(left_a), "%sa%s", heads[variant], rests[variant]) > 0 &&
              snprintf(left_b, sizeof(left_b), "%sb%s", heads[variant], rests[variant]) > 0 &&
              snprintf(none, sizeof(none), "%s[]%s", heads[variant], rests[variant]) > 0);
        for (unsigned trailing = 0; trailing < 5; ++trailing)
        {
            const char *tail = tails[trailing];
            const char *suffix = suffixes[trailing];
            /* A close on the declaration's own line keeps that line once it is gone. */
            const char *kept = tail[0] ? tail : "\r\n";
            for (unsigned remove = 0; remove < 2; ++remove)
            {
                char original[2048], expected[2048], actual[2048];
                CHECK(snprintf(original, sizeof(original),
                               "%s-- lead\r\n%s\r\n-- =[,)]= \r\n%s%s%s", prefix, a, b, tail,
                               suffix) > 0);
                fixture f = {0};
                CHECK(prepare(&f, original));
                litryn_publishing_report report;
                CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                        (litryn_source_id){91}, f.authored, NULL,
                                                        NULL, &report) == LITRYN_OK &&
                      report.result);
                CHECK(tree_apply(report.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE,
                                 remove ? "b" : "a"));
                size_t length = litryn_source_length(f.source);
                CHECK(length < sizeof(actual));
                CHECK(litryn_source_copy(f.source, 2, 0, length, actual) == LITRYN_OK);
                actual[length] = 0;
                if (remove)
                {
                    CHECK(snprintf(expected, sizeof(expected), "%s-- lead\r\n%s\r\n-- =[,)]= %s%s",
                                   left_a, a, kept, suffix) > 0);
                }
                else
                {
                    CHECK(snprintf(expected, sizeof(expected), "%s-- lead\r\n-- =[,)]= \r\n%s%s%s",
                                   left_b, b, tail, suffix) > 0);
                }
                CHECK(!strcmp(expected, actual) && outcome(actual, LITRYN_PUBLISHING_READY));
                litryn_publishing_report_destroy(&report);
                destroy(&f);
                /* The final frame disappears; its entire story and outside trivia survive. */
                f = (fixture){0};
                CHECK(prepare(&f, actual));
                CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                        (litryn_source_id){91}, f.authored, NULL,
                                                        NULL, &report) == LITRYN_OK &&
                      report.result);
                CHECK(tree_apply(report.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE,
                                 remove ? "a" : "b"));
                length = litryn_source_length(f.source);
                CHECK(length < sizeof(actual));
                CHECK(litryn_source_copy(f.source, 2, 0, length, actual) == LITRYN_OK);
                actual[length] = 0;
                CHECK(snprintf(expected, sizeof(expected), "%s-- lead\r\n-- =[,)]= %s%s", none,
                               kept, suffix) > 0);
                CHECK(!strcmp(expected, actual) && outcome(actual, LITRYN_PUBLISHING_READY));
                litryn_publishing_report_destroy(&report);
                destroy(&f);
            }
        }
    }
    return true;
}

/* A source larger than any former allowance still plans every mutation (DEVELOPMENT "No artificial
 * limits"). */
static bool mutation_large_source(void)
{
    /* The frame and its entry in the story's list are renamed together. */
    char renamed[2048], listed[2048];
    const size_t at = (size_t)(strstr(document, "\\frame(f1") - document) + 7;
    memcpy(listed, document, at);
    strcpy(listed + at, "first-long");
    strcat(listed, document + at + 2);
    const size_t entry = (size_t)(strstr(listed, "[f1,") - listed) + 1;
    memcpy(renamed, listed, entry);
    strcpy(renamed + entry, "first-long");
    strcat(renamed, listed + entry + 2);
    const size_t cap = 1048576;
    char *full = NULL;
    litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_allocate(allocator, cap + 1, 1, (void **)&full) == LITRYN_OK);
    const size_t length = strlen(renamed + 3); /* BOM remains an initial-only source marker. */
    memset(full, 'x', cap);
    full[0] = '-';
    full[1] = '-';
    full[cap - length - 1] = '\n';
    memcpy(full + cap - length, renamed + 3, length);
    full[cap] = 0;
    fixture f = {0};
    CHECK(prepare(&f, full));
    litryn_deallocate(allocator, full, cap + 1, 1);
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(allocator, f.source, (litryn_source_id){91}, f.authored,
                                            NULL, NULL, &report) == LITRYN_OK &&
          report.result);
    char bytes[1152];
    memset(bytes, '!', sizeof(bytes));
    litryn_publishing_frame_create request = create_request();
    request.after = "first-long";
    litryn_publishing_frame_plan added = {.count = 99};
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &added,
                                         true) == LITRYN_OK);
    CHECK(added.count > 0 && added.count <= 5);
    litryn_source_edit changed = {.start = 99};
    const litryn_quantity_length width = {.absolute = {5, 2, false}, .em = {0, 1, false}};
    CHECK(frame_length(report.result, f.source, (litryn_source_id){91}, 1, "first-long",
                       LITRYN_PUBLISHING_WIDTH, width, bytes, sizeof(bytes),
                       &changed) == LITRYN_OK);
    CHECK(changed.start != 99);
    const char *const order[] = {"f2", "first-long"};
    litryn_publishing_thread_plan thread = {.count = 99};
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "lede",
                                   order, 2, bytes, sizeof(bytes), &thread) == LITRYN_OK);
    CHECK(thread.count > 0 && thread.count < 99);
    litryn_publishing_thread_plan_destroy(&thread);
    CHECK(litryn_source_revision(f.source) == 1 && litryn_source_length(f.source) == cap);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

static bool suite(void)
{
    /* Unregistered calls inside a story stay evaluation diagnostics. */
    CHECK(outcome("\\story(s,through:[]){Ordinary \\unknown{generic} source.}",
                  LITRYN_PUBLISHING_READY));
    CHECK(outcome("Ordinary \\heading{generic} source.", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(outcome(document, LITRYN_PUBLISHING_READY));
    /* \\document admits style, composition and reading order only. */
    CHECK(replacement("-- exact preamble\r\n",
                      "-- exact preamble\r\n\\document(page:(width:8in,height:9in))\r\n",
                      LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("-- exact preamble\r\n", "-- exact preamble\r\nRefused text.\r\n\r\n",
                      LITRYN_PUBLISHING_UNSUPPORTED));
    /* A page's id is its subject, written first without its name or anywhere as `id:`; a
     * second value without a name has no place: it is that option's problem (3314). */
    CHECK(replacement("\\page(p1,", "\\page(id:p1,", LITRYN_PUBLISHING_READY));
    CHECK(replacement("\\page(", "\\page(p0,", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("-- exact preamble\r\n",
                      "-- exact preamble\r\n\\page(p0,width:8in,height:9in)\r\n",
                      LITRYN_PUBLISHING_READY));
    CHECK(replacement("\\page(", "\\page(unknown:1,", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("inset:0in", "inset:0in,unexpected:0", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("width:8in", "width:8in + 1em - 1em", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\n"
                  "\\page(blank,width:8in,height:10in,bleed:0in)\n"
                  "\n"
                  "\n",
                  LITRYN_PUBLISHING_READY));
    /* Former mode selectors are ordinary unsupported options, never migrations. */
    CHECK(replacement("-- exact preamble\r\n", "\\document(authoring:1)\r\n",
                      LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("-- exact preamble\r\n", "\\document(layout:(version:1))\r\n",
                      LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("width:8in", "width:8em", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(replacement("width:8in", "width:0in", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(replacement("width:8in", "rotate:8in", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("\\frame(f2,", "\\frame(f1,", LITRYN_PUBLISHING_DUPLICATE));
    /* One element-id namespace (LANGUAGE §12): a frame named like a page, a story like a
     * frame, a paginate like a story, each a duplicate. */
    CHECK(replacement("\\frame(f2,", "\\frame(p1,", LITRYN_PUBLISHING_DUPLICATE));
    CHECK(replacement("\\story(lede,", "\\story(f1,", LITRYN_PUBLISHING_DUPLICATE));
    CHECK(replacement("-- exact preamble\r\n", "-- exact preamble\r\n\\paginate(lede){Text.}\r\n",
                      LITRYN_PUBLISHING_DUPLICATE));
    /* A story's list names real frames, each once and in one list; frames take no story. */
    CHECK(replacement("[f1,f2]", "[f1,missing]", LITRYN_PUBLISHING_REFERENCE));
    CHECK(replacement("[f1,f2]", "[f1,f2,f1]", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("[f1,f2]", "[f1]", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("\\frame(f1,", "\\frame(f1,next:f2,", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("\\frame(f1,", "\\frame(f1,story:lede,", LITRYN_PUBLISHING_UNSUPPORTED));
    /* One frame named alone is the list of it, refused as `[f1]` is. */
    CHECK(replacement("through:[f1,f2]", "through:f1", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("columns:1", "columns:0", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(replacement("inset:0in", "inset:2in", LITRYN_PUBLISHING_GEOMETRY));
    /* Any count of columns that fits the frame's width; more than a count holds is refused. */
    CHECK(replacement("columns:1", "columns:100000", LITRYN_PUBLISHING_READY));
    CHECK(replacement("columns:1", "columns:4294967295", LITRYN_PUBLISHING_GEOMETRY));
    fixture f = {0};
    CHECK(prepare(&f, document));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK);
    CHECK(r.outcome == LITRYN_PUBLISHING_READY);
    size_t attempts = memory.attempts;
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_publishing_report sentinel = {.outcome = LITRYN_PUBLISHING_CYCLE};
        r = sentinel;
        CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &sentinel, sizeof(r)));
        CHECK(!memory.live_count && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(r.result, &view) == LITRYN_OK);
    CHECK(view.page_count == 1 && view.story_count == 2 && view.frame_count == 2);
    CHECK(replacement("composer:line", "composer:paragraph", LITRYN_PUBLISHING_READY));
    CHECK(view.stories[0].text_block.length && !view.stories[1].text_block.length);
    CHECK(view.stories[0].first_frame == 0 && view.stories[1].first_frame == SIZE_MAX &&
          litryn_publishing_frame_at(view.order, 0).next == 1);
    char bytes[64];
    memset(bytes, '!', sizeof(bytes));
    litryn_source_edit edit = {.start = 123};
    litryn_quantity_length original = {.absolute = {3, 1, false}, .em = {0, 1, false}};
    CHECK(frame_length(r.result, f.source, (litryn_source_id){91}, 1, "f1", LITRYN_PUBLISHING_WIDTH,
                       original, bytes, sizeof(bytes), &edit) == LITRYN_OK);
    CHECK(!edit.delete_length && !edit.insert_length && !edit.insert && bytes[0] == '!');
    litryn_quantity_length width = {.absolute = {5, 2, false}, .em = {0, 1, false}};
    litryn_source_edit unchanged = edit;
    CHECK(frame_length(r.result, f.source, (litryn_source_id){91}, 1, "f1", LITRYN_PUBLISHING_WIDTH,
                       width, bytes, 1, &edit) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&edit, &unchanged, sizeof(edit)) && bytes[0] == '!');
    CHECK(frame_length(r.result, f.source, (litryn_source_id){92}, 1, "f1", LITRYN_PUBLISHING_WIDTH,
                       width, bytes, sizeof(bytes), &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&edit, &unchanged, sizeof(edit)) && bytes[0] == '!');
    CHECK(frame_length(r.result, f.source, (litryn_source_id){91}, 1, "f1", LITRYN_PUBLISHING_WIDTH,
                       width, bytes, sizeof(bytes), &edit) == LITRYN_OK);
    CHECK(edit.delete_length == 3 && edit.insert_length == 5 && !memcmp(bytes, "2.5in", 5));
    CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
    char updated[2048];
    size_t n = litryn_source_length(f.source);
    CHECK(n < sizeof(updated));
    CHECK(litryn_source_copy(f.source, 2, 0, n, updated) == LITRYN_OK);
    updated[n] = 0;
    CHECK(!memcmp(updated, document, edit.start));
    CHECK(!strcmp(updated + edit.start + 5, document + edit.start + 3));
    CHECK(frame_length(r.result, f.source, (litryn_source_id){91}, 2, "f1", LITRYN_PUBLISHING_WIDTH,
                       width, bytes, sizeof(bytes), &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(outcome(updated, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    destroy(&f);
    return true;
}

static bool paragraph_styles(void)
{
    static const struct
    {
        const char *fields;
        litryn_publishing_outcome outcome;
    } rows[] = {
        {"leading:0pt", LITRYN_PUBLISHING_GEOMETRY},
        {"leading:-1pt", LITRYN_PUBLISHING_GEOMETRY},
        {"leading:0em", LITRYN_PUBLISHING_GEOMETRY},
        {"leading:1.4em", LITRYN_PUBLISHING_READY},
        {"space-before:1em", LITRYN_PUBLISHING_READY},
        {"space-after:0em", LITRYN_PUBLISHING_READY},
        {"space-before:-1pt", LITRYN_PUBLISHING_GEOMETRY},
        {"space-before:-0.5em", LITRYN_PUBLISHING_GEOMETRY},
        {"space-after:4", LITRYN_PUBLISHING_GEOMETRY},
        {"leading:20pt,leading:22pt", LITRYN_PUBLISHING_DUPLICATE},
        {"break-before:none", LITRYN_PUBLISHING_READY},
        {"break-before:column", LITRYN_PUBLISHING_READY},
        {"break-before:frame", LITRYN_PUBLISHING_READY},
        {"break-before:page", LITRYN_PUBLISHING_READY},
        {"break-before:spread", LITRYN_PUBLISHING_UNSUPPORTED},
        {"break-before:auto", LITRYN_PUBLISHING_UNSUPPORTED},
        {"break-before:page,break-before:column", LITRYN_PUBLISHING_DUPLICATE},
        {"unknown:true", LITRYN_PUBLISHING_UNSUPPORTED},
        {"leading:20pt,space-before:0pt,space-after:0pt", LITRYN_PUBLISHING_READY},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        char declaration[512];
        CHECK(snprintf(declaration, sizeof(declaration), "\\style(a,font-weight:700,%s)\r\n\\page(",
                       rows[i].fields) > 0);
        CHECK(replacement("\\page(", declaration, rows[i].outcome));
    }
    /* A wrapper's style and call are read from the \\block around a text owner's text; its
     * starting style from its `text-style:`. */
    const char text[] = "\n"
                        "\\style(base,font-size:12pt,composer:line)\n"
                        "\\style(derived,base:base,font-weight:700,composer:paragraph)\n"
                        "\n"
                        "\\story(a,through:[]){\\block(derived){A}}\n"
                        "\\story(b,through:[]){\\block(base,composer:paragraph){B}}\n"
                        "\\story(c,through:[]){\\block(base){C}}\n"
                        "\\story(d,through:[],text-style:derived){D}\n"
                        "\\story(e,through:[]){\\block(base){E}\nF}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(r.result, &view) == LITRYN_OK && view.story_count == 5);
    const litryn_publishing_story *s = view.stories;
    CHECK(!strcmp(s[0].wrapper_style, "derived") && !s[0].text_style[0] &&
          litryn_authored_handle_is_valid(s[0].text_wrapper));
    CHECK(!strcmp(s[1].wrapper_style, "base") &&
          litryn_authored_handle_is_valid(s[1].text_wrapper));
    CHECK(!strcmp(s[2].wrapper_style, "base") &&
          litryn_authored_handle_is_valid(s[2].text_wrapper));
    CHECK(!strcmp(s[3].text_style, "derived") && !s[3].wrapper_style[0] &&
          litryn_authored_handle_is_valid(s[3].text_style_node));
    CHECK(!s[3].text_block.length && !s[4].text_block.length && !s[4].wrapper_style[0] &&
          !s[4].text_style[0] && !litryn_authored_handle_is_valid(s[4].text_style_node) &&
          !litryn_authored_handle_is_valid(s[3].text_wrapper) &&
          !litryn_authored_handle_is_valid(s[4].text_wrapper));
    /* A text owner's own paragraph defaults are the document's: its wrapper is ordinary text. */
    CHECK(!s[0].paragraph.specified);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool named_styles(void)
{
    const char styles[] =
        "\\style(base,font-size:12pt,font-weight:700,leading:26pt)"
        "\r\n"
        "\\style(caption, for: \\caption,base:base,font-size:10pt,italic:true)\r\n\\page(";
    CHECK(replacement("\\page(", styles, LITRYN_PUBLISHING_READY));
    CHECK(replacement("\\page(", "\\style(a,base:missing,font-weight:700)\r\n\\page(",
                      LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("\\page(", "\\style(a,base:a,font-weight:700)\r\n\\page(",
                      LITRYN_PUBLISHING_CYCLE));
    CHECK(replacement("\\page(",
                      "\\style(a,base:b,font-weight:700)\r\n"
                      "\\style(b,base:a,italic:true)\r\n\\page(",
                      LITRYN_PUBLISHING_CYCLE));
    CHECK(replacement("\\page(",
                      "\\style(a,font-weight:700)\r\n"
                      "\\style(a,italic:true)\r\n\\page(",
                      LITRYN_PUBLISHING_DUPLICATE));
    CHECK(replacement("\\page(", "\\style(a,glyph-outline:true)\r\n\\page(",
                      LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(replacement("\\page(", "\\style(a,font-weight:700,font-weight:400)\r\n\\page(",
                      LITRYN_PUBLISHING_DUPLICATE));
    const char *const invalid_keeps[] = {"keep-with-next:true",
                                         "keep-with-next:none",
                                         "orphans:9",
                                         "widows:9",
                                         "orphans:-1",
                                         "widows:1/2",
                                         "orphans:2pt",
                                         "widows:false",
                                         "keep-with-next:1,keep-with-next:0",
                                         "keep-with-next:1.5",
                                         "keep-with-next:2pt"};
    for (size_t i = 0; i < sizeof(invalid_keeps) / sizeof(*invalid_keeps); ++i)
    {
        char declaration[256];
        CHECK(snprintf(declaration, sizeof(declaration), "\\style(a,%s)\r\n\\page(",
                       invalid_keeps[i]) > 0);
        CHECK(replacement("\\page(", declaration,
                          i == 8 ? LITRYN_PUBLISHING_DUPLICATE : LITRYN_PUBLISHING_GEOMETRY));
    }
    CHECK(replacement("\\page(",
                      "\\style(a,orphans:8,widows:0,keep-with-next:"
                      "0)\r\n\\page(",
                      LITRYN_PUBLISHING_READY));
    char source[4096];
    const char *insert = strstr(document, "\\page(");
    const size_t prefix = (size_t)(insert - document);
    CHECK(snprintf(source, sizeof(source), "%.*s%s%s", (int)prefix, document, styles, insert + 6) >
          0);
    fixture f = {0};
    CHECK(prepare(&f, source));
    test_allocator_state memory = {0};
    litryn_publishing_report result = {0};
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &result) == LITRYN_OK &&
          result.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(result.result, &view) == LITRYN_OK && view.style_count == 2);
    size_t style = 99;
    const size_t before = memory.attempts;
    /* Its row, then its base's: each row's record, nearest first. */
    CHECK(litryn_publishing_named_style(result.result, f.source, (litryn_source_id){91}, f.authored,
                                        "caption", &style, NULL) == LITRYN_OK &&
          style == 1 && memory.attempts == before && view.styles[1].base == 0 &&
          view.styles[0].base == SIZE_MAX);
    CHECK(litryn_publishing_named_style(result.result, f.source, (litryn_source_id){91}, f.authored,
                                        "missing", &style, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          style == 1);
    fixture other = {0};
    CHECK(prepare(&other, source));
    CHECK(litryn_publishing_named_style(result.result, other.source, (litryn_source_id){91},
                                        other.authored, "caption", &style,
                                        NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          style == 1);
    destroy(&other);
    litryn_publishing_report_destroy(&result);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= before; ++fail)
    {
        memory = (test_allocator_state){.fail_on_attempt = fail};
        litryn_publishing_report marker = {.outcome = LITRYN_PUBLISHING_CYCLE};
        result = marker;
        CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &result) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&result, &marker, sizeof(result)) && !memory.live_count &&
              !memory.metadata_error);
    }
    destroy(&f);
    return true;
}

/* A style's chain has no bound (DEVELOPMENT "No artificial limits"): 1000 styles each on the
 * last admit, walked from the leaf to the root; the same chain closed on itself is a cycle; and
 * the number of styles has no ceiling either, so 129 unrelated ones admit. */
static bool named_style_limits(void)
{
    const size_t counts[] = {1000, 1000, 129};
    for (size_t trial = 0; trial < 3; ++trial)
    {
        const size_t size = 65536;
        char *text = malloc(size);
        CHECK(text);
        size_t used = 0;
        for (size_t i = 0; i < counts[trial]; ++i)
        {
            const bool based = trial < 2 && (i || trial == 1);
            const size_t base = i ? i - 1 : counts[trial] - 1; /* The first closes the cycle. */
            const int n =
                based ? snprintf(text + used, size - used,
                                 "\\style(s%zu,base:s%zu,font-weight:700)\n", i, base)
                      : snprintf(text + used, size - used, "\\style(s%zu,font-weight:700)\n", i);
            CHECK(n > 0 && (size_t)n < size - used);
            used += (size_t)n;
        }
        CHECK(snprintf(text + used, size - used, "\\page(p,width:8in,height:10in,bleed:0in)\n") >
              0);
        fixture f = {0};
        const bool prepared = prepare(&f, text);
        free(text);
        CHECK(prepared);
        litryn_publishing_report report = {0};
        const litryn_result result = litryn_publishing_build_libraries(
            litryn_allocator_system(), f.source, (litryn_source_id){91}, f.authored, NULL, NULL,
            &report);
        CHECK(result == LITRYN_OK);
        if (trial == 1)
        {
            graph_first_problem(&report); /* The cycle stands in, its problem listed. */
            CHECK(report.outcome == LITRYN_PUBLISHING_CYCLE &&
                  report.hint == LITRYN_PUBLISHING_HINT_STYLE_CYCLE);
        }
        else
        {
            CHECK(report.outcome == LITRYN_PUBLISHING_READY && report.result);
            litryn_publishing_view view;
            CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK);
            char leaf[16];
            snprintf(leaf, sizeof(leaf), "s%zu", counts[trial] - 1);
            size_t at = SIZE_MAX;
            CHECK(litryn_publishing_named_style(report.result, f.source, (litryn_source_id){91},
                                                f.authored, trial == 0 ? leaf : "s127", &at,
                                                NULL) == LITRYN_OK);
            size_t count = 0;
            for (; at != SIZE_MAX; at = view.styles[at].base)
            {
                ++count;
            }
            CHECK(count == (trial == 0 ? 1000 : 1));
        }
        litryn_publishing_report_destroy(&report);
        destroy(&f);
    }
    return true;
}

static bool refused_with_hint(const char *text, litryn_publishing_hint hint, const char *spelled,
                              const char *message);

/* Plan a text owner's style, apply it, and expect `expected` exactly, which builds; NULL
 * `expected` is a no-op. */
static bool wrapper_edit(const char *text, const char *story, const char *style,
                         const char *expected)
{
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    char bytes[96];
    memset(bytes, '!', sizeof(bytes));
    litryn_source_edit edits[2];
    size_t count = 99;
    const litryn_result planned =
        litryn_publishing_story_style(r.result, f.source, (litryn_source_id){91}, 1, story, style,
                                      bytes, sizeof(bytes), edits, &count);
    CHECK(planned == LITRYN_OK);
    if (!expected)
    {
        CHECK(count == 0 && bytes[0] == '!');
    }
    else
    {
        CHECK(count >= 1 && count <= 2 &&
              litryn_source_apply(f.source, 1, edits, count) == LITRYN_OK);
        char changed[4096];
        const size_t length = litryn_source_length(f.source);
        CHECK(length < sizeof(changed) &&
              litryn_source_copy(f.source, 2, 0, length, changed) == LITRYN_OK);
        changed[length] = 0;
        if (strcmp(changed, expected))
        {
            fprintf(stderr, "wrapper edit gave\n%s\nexpected\n%s\n", changed, expected);
        }
        CHECK(same(changed, expected));
        CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

#define WRAPPER_STYLES \
    "\\style(base,font-weight:700,composer:line)\r\n" \
    "\\style(caption, for: \\caption,base:base,font-size:10pt)\r\n" \
    "\\page(p,width:8in,height:10in,bleed:0in)\r\n"

/* A text owner's starting style is its `text-style:` (LANGUAGE §4, §6); its text is untouched. */
static bool story_style_edits(void)
{
    /* None yet: written after the owner's name. */
    CHECK(wrapper_edit(
        WRAPPER_STYLES "\\story(s,through:[]){A \\strong{story}.}\r\n", "s", "caption",
        WRAPPER_STYLES "\\story(s,text-style:caption,through:[]){A \\strong{story}.}\r\n"));
    CHECK(wrapper_edit(WRAPPER_STYLES "\\paginate(s){\r\nA.\r\n}\r\n", "s", "base",
                       WRAPPER_STYLES "\\paginate(s, text-style: base){\r\nA.\r\n}\r\n"));
    CHECK(wrapper_edit(WRAPPER_STYLES "\\story(s,through:[]){A.}\r\n", "s", "", NULL));
    /* One written is replaced, or removed with its comma; a \block round the text stays. */
    CHECK(wrapper_edit(WRAPPER_STYLES "\\story(s, text-style: base, through:[]){A.}\r\n", "s",
                       "caption",
                       WRAPPER_STYLES "\\story(s, text-style: caption, through:[]){A.}\r\n"));
    CHECK(wrapper_edit(WRAPPER_STYLES "\\story(s,through:[],text-style:base){A.}\r\n", "s", "base",
                       NULL));
    CHECK(wrapper_edit(WRAPPER_STYLES "\\story(s, through:[], text-style: base){A.}\r\n", "s", "",
                       WRAPPER_STYLES "\\story(s, through:[]){A.}\r\n"));
    CHECK(wrapper_edit(
        WRAPPER_STYLES "\\story(s,through:[]){\\block(base,composer:line){A.}}\r\n", "s", "caption",
        WRAPPER_STYLES
        "\\story(s,text-style:caption,through:[]){\\block(base,composer:line){A.}}\r\n"));
    /* Refusals change nothing: an undeclared style, another source, no room, a stale revision. */
    fixture f = {0}, other = {0};
    const char text[] = WRAPPER_STYLES "\\story(s,text-style:base,through:[]){A.}\r\n";
    CHECK(prepare(&f, text) && prepare(&other, text));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    char bytes[64];
    memset(bytes, '!', sizeof(bytes));
    litryn_source_edit edits[2], sentinel[2];
    memset(edits, 7, sizeof(edits));
    memcpy(sentinel, edits, sizeof(edits));
    size_t count = 99;
    CHECK(litryn_publishing_story_style(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                        "missing", bytes, sizeof(bytes), edits,
                                        &count) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_story_style(r.result, other.source, (litryn_source_id){91}, 1, "s",
                                        "caption", bytes, sizeof(bytes), edits,
                                        &count) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_story_style(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                        "caption", bytes, 1, edits, &count) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_publishing_story_style(r.result, f.source, (litryn_source_id){91}, 2, "s",
                                        "caption", bytes, sizeof(bytes), edits,
                                        &count) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(edits, sentinel, sizeof(edits)) && count == 99 && bytes[0] == '!');
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    destroy(&other);
    /* `style:` is no option of a text owner: an unknown field, located. */
    CHECK(refused_with_hint(WRAPPER_STYLES "\\story(s,style:base){A.}\r\n",
                            LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "style:base", "no option"));
    CHECK(refused_with_hint(WRAPPER_STYLES "\\paginate(s,composition:(composer:line)){A.}\r\n",
                            LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "composition:", "no option"));
    return true;
}

static bool paragraph_style_comment_refusal(void)
{
    const char *const fields[] = {"leading:12pt\n-- [value]\n + 1pt",
                                  "leading\n-- [binding]\n:12pt"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[2048];
        const char *suffix = strstr(document, "\\page(");
        CHECK(suffix);
        CHECK(snprintf(source, sizeof(source), "%.*s\\style(s,%s)\r\n%s", (int)(suffix - document),
                       document, fields[i], suffix) > 0);
        fixture f = {0}, other = {0};
        CHECK(prepare(&f, source) && prepare(&other, source));
        litryn_publishing_report r;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        const litryn_quantity_length value = {.absolute = {1, 4, false}, .em = {0, 1, false}};
        char bytes[128];
        memset(bytes, '!', sizeof(bytes));
        litryn_publishing_style_plan plan = {.count = 99}, sentinel = plan;
        CHECK(litryn_publishing_style_paragraph(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                                LITRYN_PUBLISHING_LEADING, i == 1, value, false,
                                                bytes, sizeof(bytes),
                                                &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
        CHECK(litryn_publishing_style_paragraph(r.result, other.source, (litryn_source_id){91}, 1,
                                                "s", LITRYN_PUBLISHING_LEADING, false, value, false,
                                                bytes, sizeof(bytes),
                                                &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
        CHECK(litryn_source_revision(f.source) == 1 &&
              litryn_source_length(f.source) == strlen(source));
        litryn_publishing_report_destroy(&r);
        destroy(&other);
        destroy(&f);
    }
    return true;
}

static bool paragraph_style_changes(void)
{
    const struct
    {
        const char *before, *after;
        litryn_publishing_paragraph_field field;
        bool inherit;
    } rows[] = {
        {"s", "s, leading: 0.25in", LITRYN_PUBLISHING_LEADING, false},
        {"s,\n-- [left]\n \n-- [right]\n", "s,\nleading: 0.25in\n-- [left]\n \n-- [right]\n",
         LITRYN_PUBLISHING_LEADING, false},
        {"s,space-before:0pt", "s,leading:0.25in,space-before:0pt", LITRYN_PUBLISHING_LEADING,
         false},
        {"s,leading:12pt", "s,leading:0.25in", LITRYN_PUBLISHING_LEADING, false},
        {"s,leading:18pt", "s,leading:18pt", LITRYN_PUBLISHING_LEADING, false},
        {"s,\n-- [L]\n leading:12pt\n-- [R]\n,\n-- [T]\n", "s,\n-- [L]\n \n-- [R]\n\n-- [T]\n",
         LITRYN_PUBLISHING_LEADING, true},
        {"s,space-before:0pt,\n-- [keep]\n leading:12pt,space-after:2pt",
         "s,space-before:0pt,\n-- [keep]\n space-after:2pt", LITRYN_PUBLISHING_LEADING, true},
        {"s,space-before:0pt,\n-- [keep]\n leading:12pt", "s,space-before:0pt,\n-- [keep]\n ",
         LITRYN_PUBLISHING_LEADING, true},
        {"s", "s", LITRYN_PUBLISHING_LEADING, true},
        {"s,space-before:0pt,\n-- keep\r\n leading:12pt", "s,space-before:0pt,\n-- keep\r\n ",
         LITRYN_PUBLISHING_LEADING, true},
        {"s,base:b)\r\n\\style(b,leading:"
         "18pt",
         "s,leading:0.25in,base:b)\r\n"
         "\\style(b,leading:18pt",
         LITRYN_PUBLISHING_LEADING, false},
        {"s,space-before:2pt", "s,space-before:0in", LITRYN_PUBLISHING_SPACE_BEFORE, false},
        {"s", "s, space-after: 0in", LITRYN_PUBLISHING_SPACE_AFTER, false},
        {"s", "s, break-before: column", LITRYN_PUBLISHING_BREAK_BEFORE, false},
        {"s,break-before:column", "s,break-before:column", LITRYN_PUBLISHING_BREAK_BEFORE, false},
        {"s,break-before:page", "s,break-before:column", LITRYN_PUBLISHING_BREAK_BEFORE, false},
        {"s,break-before:none", "s,break-before:column", LITRYN_PUBLISHING_BREAK_BEFORE, false},
        {"s,break-before:page,\n-- keep\r\n space-after:0pt", "s,\n-- keep\r\n space-after:0pt",
         LITRYN_PUBLISHING_BREAK_BEFORE, true},
        {"s,break-before:frame", "s", LITRYN_PUBLISHING_BREAK_BEFORE, true},
        {"s", "s, keep-with-next: 1", LITRYN_PUBLISHING_KEEP_WITH_NEXT, false},
        {"s,keep-with-next:1", "s,keep-with-next:1", LITRYN_PUBLISHING_KEEP_WITH_NEXT, false},
        {"s,keep-with-next:0", "s,keep-with-next:1", LITRYN_PUBLISHING_KEEP_WITH_NEXT, false},
        {"s,keep-with-next:3", "s,keep-with-next:1", LITRYN_PUBLISHING_KEEP_WITH_NEXT, false},
        {"s,keep-with-next:1", "s", LITRYN_PUBLISHING_KEEP_WITH_NEXT, true},
        {"s", "s, orphans: 1", LITRYN_PUBLISHING_ORPHANS, false},
        {"s,widows:2", "s,widows:1", LITRYN_PUBLISHING_WIDOWS, false},
        {"s,widows:1", "s,widows:1", LITRYN_PUBLISHING_WIDOWS, false},
        {"s,orphans:8,\n-- keep\r\n widows:2", "s,\n-- keep\r\n widows:2",
         LITRYN_PUBLISHING_ORPHANS, true},
        {"s", "s, drop-cap: 1", LITRYN_PUBLISHING_DROP_CAP, false},
        {"s,drop-cap:3", "s,drop-cap:1", LITRYN_PUBLISHING_DROP_CAP, false},
        {"s,drop-cap:1", "s,drop-cap:1", LITRYN_PUBLISHING_DROP_CAP, false},
        {"s,drop-cap:3,drop-cap-letters:2", "s,drop-cap-letters:2", LITRYN_PUBLISHING_DROP_CAP,
         true}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        char source[2048], expected[2048], actual[2048], bytes[128];
        const char *suffix = strstr(document, "\\page(");
        CHECK(suffix);
        CHECK(snprintf(source, sizeof(source), "%.*s\\style(%s)\r\n%s", (int)(suffix - document),
                       document, rows[i].before, suffix) > 0);
        CHECK(snprintf(expected, sizeof(expected), "%.*s\\style(%s)\r\n%s",
                       (int)(suffix - document), document, rows[i].after, suffix) > 0);
        fixture f = {0};
        CHECK(prepare(&f, source));
        litryn_publishing_report r;
        if (built(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                    (litryn_source_id){91}, f.authored, NULL, NULL,
                                                    &r),
                  &r) != LITRYN_OK ||
            !r.result)
            fprintf(stderr, "style row %zu does not build: %s\n", i, rows[i].before);
        CHECK(r.result);
        if (i == 0)
        {
            litryn_quantity_length relative = {.absolute = {0, 1, false}, .em = {9, 5, false}};
            char spelled[64];
            CHECK(litryn_publishing_paragraph_spelling(r.result, LITRYN_PUBLISHING_LEADING,
                                                       relative, 0, spelled) == LITRYN_OK);
            CHECK(!strcmp(spelled, "1.8em"));
            CHECK(litryn_publishing_paragraph_spelling(r.result, LITRYN_PUBLISHING_LEADING,
                                                       relative, LITRYN_PUBLISHING_UNIT_PT,
                                                       spelled) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(litryn_publishing_paragraph_spelling(r.result, LITRYN_PUBLISHING_SPACE_AFTER,
                                                       relative, 0,
                                                       spelled) == LITRYN_ERROR_INVALID_ARGUMENT);
            relative.em.negative = true;
            CHECK(litryn_publishing_paragraph_spelling(r.result, LITRYN_PUBLISHING_LEADING,
                                                       relative, 0,
                                                       spelled) == LITRYN_ERROR_INVALID_ARGUMENT);
            relative.em.negative = false;
            relative.absolute.numerator = 1;
            CHECK(litryn_publishing_paragraph_spelling(r.result, LITRYN_PUBLISHING_LEADING,
                                                       relative, 0,
                                                       spelled) == LITRYN_ERROR_INVALID_ARGUMENT);
        }
        const bool spacing = rows[i].field == LITRYN_PUBLISHING_SPACE_BEFORE ||
                             rows[i].field == LITRYN_PUBLISHING_SPACE_AFTER;
        const litryn_quantity_length value = {.absolute = {spacing ? 0 : 1, spacing ? 1 : 4, false},
                                              .em = {0, 1, false}};
        litryn_publishing_style_plan plan;
        CHECK(litryn_publishing_style_paragraph(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                                rows[i].field, rows[i].inherit, value, true, bytes,
                                                sizeof(bytes), &plan) == LITRYN_OK);
        CHECK((plan.count == 0) == !strcmp(rows[i].before, rows[i].after));
        litryn_publishing_style_plan denied = {.count = 99}, sentinel = denied;
        char untouched[128];
        memset(untouched, '!', sizeof(untouched));
        const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
        CHECK(litryn_publishing_style_paragraph(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                                LITRYN_PUBLISHING_LEADING, false, zero, false,
                                                untouched, sizeof(untouched),
                                                &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        CHECK(litryn_publishing_style_paragraph(r.result, f.source, (litryn_source_id){91}, 1,
                                                "missing", rows[i].field, rows[i].inherit, value,
                                                true, untouched, sizeof(untouched),
                                                &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        CHECK(litryn_publishing_style_paragraph(r.result, f.source, (litryn_source_id){91}, 2, "s",
                                                rows[i].field, rows[i].inherit, value, true,
                                                untouched, sizeof(untouched),
                                                &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        if (plan.count &&
            (plan.edits[0].insert_length || (plan.count == 2 && plan.edits[1].insert_length)))
        {
            CHECK(litryn_publishing_style_paragraph(
                      r.result, f.source, (litryn_source_id){91}, 1, "s", rows[i].field,
                      rows[i].inherit, value, true, untouched, 0, &denied) == LITRYN_ERROR_LIMIT);
            CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        }
        if (plan.count)
        {
            CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        }
        const size_t n = litryn_source_length(f.source);
        CHECK(n < sizeof(actual));
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, n, actual) ==
              LITRYN_OK);
        actual[n] = 0;
        if (strcmp(actual, expected))
        {
            fprintf(stderr, "style edit row=%zu\n%s\nEXPECTED\n%s\n", i, actual, expected);
        }
        CHECK(same(actual, expected));
        CHECK(outcome(actual, LITRYN_PUBLISHING_READY));
        if (plan.count)
        {
            CHECK(litryn_publishing_style_paragraph(
                      r.result, f.source, (litryn_source_id){91}, litryn_source_revision(f.source),
                      "s", rows[i].field, rows[i].inherit, value, true, untouched,
                      sizeof(untouched), &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        }
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    return true;
}

static bool text_style_refusals(void)
{
    const char *records[] = {",font-family:\n-- [binding]\n\"A--B\"",
                             ",font-size:1in\n-- quantity\n /4"};
    for (size_t row = 0; row < 2; ++row)
    {
        char text[2048];
        const char *suffix = strstr(document, "\\page(");
        CHECK(suffix);
        CHECK(snprintf(text, sizeof(text), "%.*s\\style(s%s)\r\n%s", (int)(suffix - document),
                       document, records[row], suffix) > 0);
        fixture f = {0};
        CHECK(prepare(&f, text));
        litryn_publishing_report r;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        litryn_publishing_property_change change = {
            .field = row ? LITRYN_PRESENTATION_SIZE : LITRYN_PRESENTATION_FAMILY, .inherit = true};
        char storage[640];
        memset(storage, '!', sizeof(storage));
        litryn_publishing_style_plan denied = {.count = 99}, sentinel = denied;
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, storage, sizeof(storage),
                                               &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && storage[0] == '!' &&
              litryn_source_revision(f.source) == 1);
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    return true;
}

static bool text_style_size_boundary(void)
{
    char text[2048];
    const char *suffix = strstr(document, "\\page(");
    CHECK(suffix);
    CHECK(snprintf(text, sizeof(text), "%.*s\\style(s)\r\n%s", (int)(suffix - document), document,
                   suffix) > 0);
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    /* A family of any length: 1000 bytes, each escaped when written. A NUL in it refuses; room
     * too small for its spelling refuses, the room and the plan untouched. */
    static unsigned char family[1000];
    memset(family, '\\', sizeof(family));
    static char bytes[2048];
    litryn_publishing_style_plan plan = {.count = 99}, sentinel = plan;
    litryn_publishing_property_change change = {
        .field = LITRYN_PRESENTATION_FAMILY, .text = family, .length = sizeof(family)};
    memset(bytes, '!', sizeof(bytes));
    family[8] = 0;
    CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                           change, bytes, sizeof(bytes),
                                           &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    family[8] = '"';
    CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                           change, bytes, 2016, &plan) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                           change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
    CHECK(plan.count == 1 && plan.edits[0].insert_length == 2017);
    CHECK(!memcmp(plan.edits[0].insert, ", font-family: \"", 16));
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    const size_t n = litryn_source_length(f.source);
    static char actual[8192];
    CHECK(n < sizeof(actual));
    CHECK(litryn_source_copy(f.source, 2, 0, n, actual) == LITRYN_OK);
    actual[n] = 0;
    CHECK(outcome(actual, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool text_style_changes(void)
{
    const struct
    {
        const char *before, *after, *text;
        litryn_presentation_property field;
        bool inherit, boolean;
    } rows[] = {
        {"", ", font-size: 18pt", "", LITRYN_PRESENTATION_SIZE, false, false},
        {",font-size:12pt,\n-- keep\r\n font-weight:400",
         ",font-size:18pt,\n-- keep\r\n font-weight:400", "", LITRYN_PRESENTATION_SIZE, false,
         false},
        {",font-size:18pt", ",font-size:18pt", "", LITRYN_PRESENTATION_SIZE, false, false},
        {",font-size:12pt,\n-- keep\r\n font-weight:400", ",\n-- keep\r\n font-weight:400", "",
         LITRYN_PRESENTATION_SIZE, true, false},
        {",font-family:\"Old--family\"", ",font-family:\"A \\\"quoted\\\" \\\\ family\"",
         "A \"quoted\" \\ family", LITRYN_PRESENTATION_FAMILY, false, false},
        {",font-family:\"A--B\",\n-- tail\r\n", ",\n-- tail\r\n", "", LITRYN_PRESENTATION_FAMILY,
         true, false},
        {",language:en", ",language:\"da-dk\"", "DA-dk", LITRYN_PRESENTATION_LANGUAGE, false,
         false},
        {",italic:false", ",font-weight:700,italic:false", "", LITRYN_PRESENTATION_STRONG, false,
         true},
        {",italic:false", ",italic:true", "", LITRYN_PRESENTATION_EMPHASIS, false, true},
        {",italic:false", ",italic:toggle", "toggle", LITRYN_PRESENTATION_EMPHASIS, false, false},
        {"", "", "", LITRYN_PRESENTATION_EMPHASIS, true, false},
        {",font-weight:400,\n-- gap\r\n italic:true", ",font-weight:400,\n-- gap\r\n ", "",
         LITRYN_PRESENTATION_EMPHASIS, true, false}};

    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        char source[2048], expected[2048], actual[2048], storage[640];
        const char *suffix = strstr(document, "\\page(");
        CHECK(suffix);
        CHECK(snprintf(source, sizeof(source), "%.*s\\style(s%s)\r\n%s", (int)(suffix - document),
                       document, rows[row].before, suffix) > 0);
        CHECK(snprintf(expected, sizeof(expected), "%.*s\\style(s%s)\r\n%s",
                       (int)(suffix - document), document, rows[row].after, suffix) > 0);
        fixture f = {0};
        CHECK(prepare(&f, source));
        litryn_publishing_report report;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &report) == LITRYN_OK &&
              report.result);
        litryn_publishing_property_change change = {
            .field = rows[row].field,
            .inherit = rows[row].inherit,
            .boolean = rows[row].boolean,
            .size = {.absolute = {1, 4, false}, .em = {0, 1, false}},
            .text = (const unsigned char *)rows[row].text,
            .length = strlen(rows[row].text)};
        litryn_publishing_style_plan plan;
        CHECK(litryn_publishing_style_property(report.result, f.source, (litryn_source_id){91}, 1,
                                               "s", change, storage, sizeof(storage),
                                               &plan) == LITRYN_OK);
        CHECK((plan.count == 0) == !strcmp(source, expected));
        char untouched[640];
        memset(untouched, '!', sizeof(untouched));
        litryn_publishing_style_plan denied = {.count = 99}, sentinel = denied;
        litryn_publishing_property_change invalid[] = {
            {.field = LITRYN_PRESENTATION_PROPERTY_COUNT},
            {.field = LITRYN_PRESENTATION_SIZE,
             .size = {.absolute = {0, 1, false}, .em = {0, 1, false}}},
            {.field = LITRYN_PRESENTATION_SIZE,
             .size = {.absolute = {1, 1, true}, .em = {0, 1, false}}},
            {.field = LITRYN_PRESENTATION_SIZE,
             .size = {.absolute = {1, 2, false}, .em = {1, 1, false}}},
            {.field = LITRYN_PRESENTATION_FAMILY, .text = (const unsigned char *)"", .length = 0},
            {.field = LITRYN_PRESENTATION_FAMILY,
             .text = (const unsigned char *)"bad\nname",
             .length = 8},
            {.field = LITRYN_PRESENTATION_FAMILY,
             .text = (const unsigned char *)"\xff",
             .length = 1},
            {.field = LITRYN_PRESENTATION_LANGUAGE,
             .text = (const unsigned char *)"--en",
             .length = 4},
            {.field = LITRYN_PRESENTATION_EMPHASIS,
             .text = (const unsigned char *)"flip",
             .length = 4}};
        for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        {
            CHECK(litryn_publishing_style_property(report.result, f.source, (litryn_source_id){91},
                                                   1, "s", invalid[i], untouched, sizeof(untouched),
                                                   &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        }
        CHECK(litryn_publishing_style_property(report.result, f.source, (litryn_source_id){91}, 2,
                                               "s", change, untouched, sizeof(untouched),
                                               &denied) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        if (plan.count &&
            (plan.edits[0].insert_length || (plan.count == 2 && plan.edits[1].insert_length)))
        {
            CHECK(litryn_publishing_style_property(report.result, f.source, (litryn_source_id){91},
                                                   1, "s", change, untouched, 0,
                                                   &denied) == LITRYN_ERROR_LIMIT);
            CHECK(!memcmp(&denied, &sentinel, sizeof(denied)) && untouched[0] == '!');
        }
        if (plan.count)
        {
            CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        }
        const size_t n = litryn_source_length(f.source);
        CHECK(n < sizeof(actual));
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, n, actual) ==
              LITRYN_OK);
        actual[n] = 0;
        if (strcmp(actual, expected))
        {
            fprintf(stderr, "text style row%zu\n%s\nEXPECTED\n%s\n", row, actual, expected);
        }
        CHECK(same(actual, expected));
        CHECK(outcome(actual, LITRYN_PUBLISHING_READY));
        litryn_publishing_report_destroy(&report);
        destroy(&f);
    }
    return true;
}

static bool page_order(void)
{
    /* Units are declared pages and paginates; a paginate moves as one declaration. */
    const char first[] = "\\page(p1,\n"
                         "-- first record\r\n"
                         " width:8in,height:10in){\r\n"
                         "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\r\n"
                         "}";
    const char second[] = "\\page(p2,height:9in,width:7in)";
    const char third[] = "\\paginate(p3,width:6in,height:8in){More.}";
    const char prefix[] = "\xef\xbb\xbf-- preamble\r\n";
    const char gap[] = "\r\n-- gap remains in this slot\r\n";
    const char suffix[] = "\r\n"
                          " -- trailing\r\n"
                          "\\story(s,through:[f]){Exact text.}\r\n";
    char original[2048], expected[2048];
    CHECK(snprintf(original, sizeof(original), "%s%s%s%s\r\n%s%s", prefix, first, gap, second,
                   third, suffix) > 0);
    CHECK(snprintf(expected, sizeof(expected), "%s%s%s%s\r\n%s%s", prefix, second, gap, first,
                   third, suffix) > 0);
    fixture f = {0};
    CHECK(prepare(&f, original));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    const char *const order[] = {"p2", "p1", "p3"};
    test_allocator_state memory = {0};
    litryn_publishing_page_plan plan;
    CHECK(
        litryn_publishing_reorder_pages(test_allocator_make(&memory), graph.result, f.source,
                                        (litryn_source_id){91}, 1, order, 3, &plan) == LITRYN_OK &&
        plan.count == 2 && plan.length == strlen(first) + strlen(second) && memory.live_count == 2);
    CHECK(plan.edits[0].start < plan.edits[1].start &&
          plan.edits[0].delete_length == strlen(first) &&
          plan.edits[0].insert_length == strlen(second) &&
          !memcmp(plan.edits[0].insert, second, strlen(second)) &&
          !memcmp(plan.edits[1].insert, first, strlen(first)));
    litryn_publishing_page_plan marker;
    memset(&marker, 0x5a, sizeof(marker));
    litryn_publishing_page_plan denied = marker;
    const size_t live = memory.live_count;
    memory.fail_on_attempt = memory.attempts + 1;
    CHECK(litryn_publishing_reorder_pages(test_allocator_make(&memory), graph.result, f.source,
                                          (litryn_source_id){91}, 1, order, 3,
                                          &denied) == LITRYN_ERROR_OUT_OF_MEMORY &&
          !memcmp(&denied, &marker, sizeof(marker)) && memory.live_count == live);
    memory.fail_on_attempt = 0;
    for (unsigned bad = 0; bad < 7; ++bad)
    {
        /* A long name no page has is an unknown page like any other. */
        char unknown_name[200];
        memset(unknown_name, 'x', sizeof(unknown_name) - 1);
        unknown_name[sizeof(unknown_name) - 1] = 0;
        const char *invalid[3];
        memcpy(invalid, order, sizeof(invalid));
        if (bad == 0)
        {
            invalid[1] = invalid[0];
        }
        if (bad == 1)
        {
            invalid[0] = "missing";
        }
        if (bad == 2)
        {
            invalid[0] = unknown_name;
        }
        const size_t before = memory.attempts;
        CHECK(litryn_publishing_reorder_pages(test_allocator_make(&memory), graph.result, f.source,
                                              (litryn_source_id){bad == 5 ? 92 : 91},
                                              bad == 4 ? 2 : 1, bad == 6 ? NULL : invalid,
                                              bad == 3 ? 2 : 3,
                                              &denied) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !memcmp(&denied, &marker, sizeof(marker)) && memory.attempts == before);
    }
    const char *const identity[] = {"p1", "p2", "p3"};
    const size_t before = memory.attempts;
    litryn_publishing_page_plan noop;
    CHECK(litryn_publishing_reorder_pages(test_allocator_make(&memory), graph.result, f.source,
                                          (litryn_source_id){91}, 1, identity, 3,
                                          &noop) == LITRYN_OK &&
          !noop.count && !noop.bytes && !noop.length && memory.attempts == before);
    litryn_publishing_page_plan_destroy(&noop);
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    char actual[2048];
    const size_t size = litryn_source_length(f.source);
    CHECK(size == strlen(original) && size == strlen(expected) && size < sizeof(actual));
    CHECK(litryn_source_copy(f.source, 2, 0, size, actual) == LITRYN_OK);
    actual[size] = 0;
    CHECK(!memcmp(actual, expected, size + 1));
    CHECK(litryn_publishing_reorder_pages(test_allocator_make(&memory), graph.result, f.source,
                                          (litryn_source_id){91}, 2, identity, 3,
                                          &denied) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !memcmp(&denied, &marker, sizeof(marker)));
    litryn_publishing_page_plan_destroy(&plan);
    CHECK(!memory.live_count && !memory.metadata_error);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    CHECK(prepare(&f, actual));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.page_count == 3 &&
          !strcmp(litryn_publishing_page_at(v.order, 0).id, "p2") &&
          !strcmp(litryn_publishing_page_at(v.order, 1).id, "p1") &&
          !strcmp(litryn_publishing_page_at(v.order, 2).id, "@p3/1") &&
          litryn_publishing_frame_at(v.order, 0).page == 1 &&
          !strcmp(v.stories[litryn_publishing_frame_at(v.order, 0).definition->story].id, "s") &&
          litryn_publishing_frame_at(v.order, 0).next == SIZE_MAX &&
          !strcmp(litryn_publishing_frame_at(v.order, 0).definition->own_page_id, "p1"));
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

static bool decoration_mutations(void)
{
    const char *prefix = "\xef\xbb\xbf-- exact\r\n";
    const char *suffix =
        "\r\n\\artwork(base){\\frame(header,x:1in,y:0in,width:3in,height:1in){Header}}"
        "\r\n\\artwork(other){\\frame(footer,x:1in,y:8in,width:3in,height:1in){Footer}}\r\n";

    static const struct
    {
        const char *before, *after;
        const char *list[2];
        size_t count;
        litryn_result result;
    } cases[] = {
        /* Appended last, so a positional subject stays first. */
        {"\\page(p,width:8in,height:10in)",
         "\\page(p,width:8in,height:10in, decorations: base)",
         {"base"},
         1,
         LITRYN_OK},
        {"\\page(p,width:8in,height:10in,)",
         "\\page(p,width:8in,height:10in,decorations: base)",
         {"base"},
         1,
         LITRYN_OK},
        {"\\page(p,width:8in,height:10in,decorations:[base])",
         "\\page(p,width:8in,height:10in,decorations:[base, other])",
         {"base", "other"},
         2,
         LITRYN_OK},
        {"\\page(p,width:8in,height:10in,decorations:[base])",
         "\\page(p,width:8in,height:10in,decorations:[])",
         {NULL},
         0,
         LITRYN_OK},
        /* Nothing to write: no edit, whether the one is written alone or in brackets. */
        {"\\page(p,width:8in,height:10in,decorations:[base])",
         "\\page(p,width:8in,height:10in,decorations:[base])",
         {"base"},
         1,
         LITRYN_OK},
        {"\\page(p,width:8in,height:10in,decorations:base)",
         "\\page(p,width:8in,height:10in,decorations:base)",
         {"base"},
         1,
         LITRYN_OK},
        /* One left of two is written alone; one added to one alone gains brackets. */
        {"\\page(p,width:8in,height:10in,decorations:[base, other])",
         "\\page(p,width:8in,height:10in,decorations:base)",
         {"base"},
         1,
         LITRYN_OK},
        {"\\page(p,width:8in,height:10in,decorations:base)",
         "\\page(p,width:8in,height:10in,decorations:[base, other])",
         {"base", "other"},
         2,
         LITRYN_OK},
        {"\\page(p,width:8in,height:10in)",
         "\\page(p,width:8in,height:10in)",
         {NULL},
         0,
         LITRYN_OK},
        /* A record by page and a commented list are edited in source. */
        {"\\page(p,width:8in,height:10in,decorations:(rest:[base]))",
         "\\page(p,width:8in,height:10in,decorations:(rest:[base]))",
         {"other"},
         1,
         LITRYN_ERROR_INVALID_ARGUMENT},
        {"\\page(p,width:8in,height:10in,decorations:[base -- keep\r\n])",
         "\\page(p,width:8in,height:10in,decorations:[base -- keep\r\n])",
         {"other"},
         1,
         LITRYN_ERROR_INVALID_ARGUMENT},
        {"\\page(p,width:8in,height:10in)",
         "\\page(p,width:8in,height:10in)",
         {"missing"},
         1,
         LITRYN_ERROR_INVALID_ARGUMENT},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[2048], expected[2048], actual[2048], bytes[1152];
        CHECK(snprintf(source, sizeof(source), "%s%s%s", prefix, cases[i].before, suffix) > 0 &&
              snprintf(expected, sizeof(expected), "%s%s%s", prefix, cases[i].after, suffix) > 0);
        fixture f = {0};
        CHECK(prepare(&f, source));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &graph) == LITRYN_OK);
        CHECK(graph.result);
        /* A stale revision, source id, owner or artwork touches no caller-owned plan bytes. */
        litryn_publishing_frame_plan refused = {.count = 998};
        memset(bytes, '!', sizeof(bytes));
        const char *const base[] = {"base"};
        CHECK(litryn_publishing_owner_decorations(graph.result, f.source, (litryn_source_id){91}, 2,
                                                  "p", base, 1, bytes, sizeof(bytes),
                                                  &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
              refused.count == 998 && bytes[0] == '!');
        CHECK(litryn_publishing_owner_decorations(graph.result, f.source, (litryn_source_id){92}, 1,
                                                  "p", base, 1, bytes, sizeof(bytes),
                                                  &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
              refused.count == 998 && bytes[0] == '!');
        CHECK(litryn_publishing_owner_decorations(graph.result, f.source, (litryn_source_id){91}, 1,
                                                  "missing", base, 1, bytes, sizeof(bytes),
                                                  &refused) == LITRYN_ERROR_INVALID_ARGUMENT &&
              refused.count == 998 && bytes[0] == '!');
        litryn_publishing_frame_plan plan = {.count = 999};
        const litryn_result result = litryn_publishing_owner_decorations(
            graph.result, f.source, (litryn_source_id){91}, 1, "p", cases[i].list, cases[i].count,
            bytes, sizeof(bytes), &plan);
        if (result != cases[i].result)
        {
            fprintf(stderr, "decoration mutation %zu returned %d\n", i, (int)result);
        }
        CHECK(result == cases[i].result);
        if (result != LITRYN_OK)
        {
            CHECK(plan.count == 999);
        }
        else
        {
            CHECK((plan.count == 0) == !strcmp(source, expected));
        }
        if (result == LITRYN_OK && plan.count)
        {
            CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        }
        const size_t length = litryn_source_length(f.source);
        CHECK(length < sizeof(actual) &&
              litryn_source_copy(f.source, litryn_source_revision(f.source), 0, length, actual) ==
                  LITRYN_OK);
        actual[length] = 0;
        if (strcmp(actual, expected))
        {
            fprintf(stderr, "decoration mutation %zu actual [%s] expected [%s]\n", i, actual,
                    expected);
        }
        CHECK(same(actual, expected) && outcome(actual, LITRYN_PUBLISHING_READY));
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS decorations: append, replace, clear, no-op, and refusals that change nothing");
    return true;
}

/* Uses that differ in their inputs share the authored text and numbers.
 * Their widths, substitutions and page identities belong to their frames. */
static bool placed_story(void)
{
    static const char source[] =
        "\\artwork(card, inputs: (w: 3in, word: \"Hello\")){\n"
        "\\frame(box, width: w, height: 1in){\\list(kind: numbered, start: 4){\\item{\\word}}}}\n"
        "\\page(p){\\card(w: 2in, word: \"First\")\\card(w: 4in, word: \"Second\", y: 1in)}\n"
        "\\paginate(body){Body text.}\n";
    fixture f = {0};
    CHECK(prepare(&f, source));
    litryn_publishing_report r = {0};
    litryn_publishing_view v;
    CHECK(build_named_files(&f, source, &r) && r.result &&
          litryn_publishing_get(r.result, &v) == LITRYN_OK);
    CHECK(v.story_count == 3 && v.written_story_count == 2 && v.single_story_count == 1);
    const litryn_publishing_story_view a = litryn_publishing_story_at(r.result, 1);
    const litryn_publishing_story_view b = litryn_publishing_story_at(r.result, 2);
    CHECK(a.definition == b.definition && a.definition == v.stories + 1);
    CHECK(a.written == b.written && a.definition->repeated && a.definition->outside_reading_order);
    CHECK(litryn_publishing_semantics(r.result)->stories.length == 2 &&
          litryn_semantic_count(litryn_publishing_semantics(r.result)) == 1);
    CHECK(a.columns != b.columns && a.columns->narrowest > 0 &&
          b.columns->narrowest == 2 * a.columns->narrowest);
    CHECK(a.first_frame != b.first_frame && strcmp(a.id, b.id));
    CHECK(litryn_publishing_story_named(r.result, "@p/card:1/box", 13) == 1 &&
          litryn_publishing_story_named(r.result, "@p/card:2/box", 13) == 2);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool nested_artwork_text(void)
{
    /* A repeated story that no page selects still checks its body. */
    CHECK(refused_with_hint("\\artwork(badge){\\frame(box, width: 1in, height: 0.3in){Badge}}\n"
                            "\\document(header: {Up \\badge})\n"
                            "\\paginate(text, header: none){Body}\n",
                            LITRYN_PUBLISHING_HINT_NESTED_TEXT, "\\badge", "repeated text"));
    return true;
}

static bool decoration_furniture(void)
{
    static const char source[] =
        "\357\273\277-- exact\r\n"
        "\r\n"
        "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base])\r\n"
        "\\page(q,width:9in,height:11in,bleed:0in,decorations:[base],)\r\n"
        "\r\n"
        "\\story(s,through:[],){Story}\r\n"
        "\r\n"
        "\r\n"
        "\\style(caption, for: \\caption,font-size:10pt)\r\n"
        "\\style(boxed, fill: black)\r\n"
        "\r\n"
        "\\artwork(base){\r\n"
        "\\frame(header,x:1in,y:0.5in,width:6in,height:0.5in,style:boxed){\\block(caption){A "
        "\\strong{header}}}\r\n"
        "\\frame(folio,x:1in,y:9in,width:6in,height:0.5in,){Footer}\r\n"
        "}\r\n";
    fixture f = {0};
    CHECK(prepare(&f, source));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.furniture_count == 2 &&
          v.copy_count == 4 && v.instance_count == 4 && v.single_story_count == 1 &&
          v.written_story_count == 3 && !v.stories[0].repeated &&
          v.stories[0].outside_reading_order && v.source_frame_count == 0 &&
          v.generated_frame_count == 0 && v.story_count == 5 && v.frame_count == 4);
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_publishing_copy copy = litryn_publishing_copy_at(r.result, i);
        const litryn_publishing_story_view text = litryn_publishing_story_at(r.result, i + 1);
        const litryn_publishing_frame_view frame = litryn_publishing_frame_at(r.result, i);
        CHECK(copy.text == v.instances + i && copy.page == i / 2 && copy.text->item == i % 2 &&
              copy.story == i + 1 && copy.frame == i);
        /* Two pages and distinct placement rows still read one written story. */
        CHECK(text.definition == litryn_publishing_story_at(r.result, 1 + i % 2).definition);
        CHECK(text.columns == &v.instances[i].columns && text.columns->regions == 1 &&
              text.columns->narrowest > 0);
        /* The decoration paints first on each page, its items in the artwork's order. */
        CHECK(frame.paint == 1 + i % 2);
        CHECK(text.copy.text == copy.text && text.copy.page == copy.page &&
              text.written == 1 + i % 2 && text.definition == v.stories + text.written &&
              text.definition->repeated && text.definition->outside_reading_order &&
              text.definition->sequence == SIZE_MAX && frame.definition->instance == i + 1 &&
              frame.page == i / 2 && frame.story == i + 1 && text.first_frame == i &&
              frame.next == SIZE_MAX);
        CHECK(!strcmp(text.definition->id, frame.id) &&
              !strcmp(text.definition->id, frame.definition->story_id));
        /* The header's style is its object style, its fill; its text is wrapped. */
        CHECK(!!v.furniture[i % 2].paint_box == (i % 2 == 0) &&
              !!text.definition->text_body.length == (i % 2 == 0));
        CHECK(v.instances[i].resolved.story == text.written &&
              v.furniture[i % 2].story == text.written);
        CHECK(v.instances[i].resolved.lengths[3].absolute.numerator == 1 &&
              v.instances[i].resolved.lengths[3].absolute.denominator == 2);
    }
    char bytes[1152];
    const char *const instance_id = "@p/base/header";
    CHECK(litryn_publishing_story_named(r.result, instance_id, strlen(instance_id)) == 1 &&
          litryn_publishing_story_named(r.result, "@q/base/folio", 13) == 4 &&
          litryn_publishing_story_named(r.result, "s", 1) == 0 &&
          litryn_publishing_story_named(r.result, "q/base/folio", 12) == SIZE_MAX &&
          litryn_publishing_story_named(r.result, "@q/base/foli", 12) == SIZE_MAX);
    memset(bytes, '!', sizeof(bytes));
    litryn_source_edit edit = {.start = 998};
    litryn_source_edit pair[2] = {{.start = 998}, {.start = 998}};
    size_t edits = 99;
    CHECK(litryn_publishing_story_style(r.result, f.source, (litryn_source_id){91}, 1, instance_id,
                                        "caption", bytes, sizeof(bytes), pair,
                                        &edits) == LITRYN_ERROR_INVALID_ARGUMENT &&
          pair[0].start == 998 && edits == 99 && bytes[0] == '!');
    CHECK(frame_length(r.result, f.source, (litryn_source_id){91}, 1, instance_id,
                       LITRYN_PUBLISHING_WIDTH,
                       litryn_publishing_frame_at(v.order, 0).definition->lengths[2], bytes,
                       sizeof(bytes), &edit) == LITRYN_ERROR_INVALID_ARGUMENT &&
          edit.start == 998 && bytes[0] == '!');
    litryn_publishing_frame_plan frame_plan = {.count = 999};
    CHECK(!tree_apply(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, instance_id));
    litryn_publishing_frame_create request = create_request();
    request.story = instance_id;
    request.page = "p";
    CHECK(litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1, &request,
                                         bytes, sizeof(bytes), &frame_plan,
                                         true) == LITRYN_ERROR_INVALID_ARGUMENT &&
          frame_plan.count == 999 && bytes[0] == '!');
    litryn_publishing_thread_plan thread = {.count = 999};
    const char *const order = instance_id;
    CHECK(litryn_publishing_thread(r.result, f.source, (litryn_source_id){91}, 1, instance_id,
                                   &order, 1, bytes, sizeof(bytes),
                                   &thread) == LITRYN_ERROR_INVALID_ARGUMENT &&
          thread.count == 999 && bytes[0] == '!');
    CHECK(litryn_source_revision(f.source) == 1 &&
          litryn_source_length(f.source) == strlen(source));
    /* Values detach without acquiring source mutation authority. */
    destroy(&f);
    CHECK(!strcmp(v.instances[2].resolved.id, "header") && v.instances[2].page == 1);
    const size_t sites = memory.attempts;
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    CHECK(prepare(&f, source));
    for (size_t failure = 1; failure <= sites; ++failure)
    {
        memory = (test_allocator_state){.fail_on_attempt = failure};
        const litryn_publishing_report marker = {.outcome = LITRYN_PUBLISHING_DUPLICATE};
        r = marker;
        CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&r, &marker, sizeof(r)) && !memory.live_count && !memory.metadata_error);
    }
    destroy(&f);

    static const struct
    {
        const char *from, *to;
        litryn_publishing_outcome expected;
    } cases[] = {
        {"decorations:[base])", "decorations:[missing])", LITRYN_PUBLISHING_UNSUPPORTED},
        {"decorations:[base])", "decorations:(first:[base]))", LITRYN_PUBLISHING_UNSUPPORTED},
        {"decorations:[base],)", "decorations:(odd:[base]),)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"style:boxed", "style:missing", LITRYN_PUBLISHING_UNSUPPORTED},
        /* No style is no `style:`, as on a page's frame. */
        {"style:boxed", "style:none", LITRYN_PUBLISHING_STRUCTURE},
        {"\\frame(folio,", "\\frame(header,", LITRYN_PUBLISHING_DUPLICATE},
        {"\\artwork(base)", "\\artwork(base,base:other)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"style:boxed", "z:1,style:boxed", LITRYN_PUBLISHING_UNSUPPORTED},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const char *at = strstr(source, cases[i].from);
        CHECK(at != NULL);
        char changed[4096];
        CHECK(snprintf(changed, sizeof(changed), "%.*s%s%s", (int)(at - source), source,
                       cases[i].to, at + strlen(cases[i].from)) > 0);
        if (!outcome(changed, cases[i].expected))
        {
            fprintf(stderr, "decoration case %zu\n", i);
            return false;
        }
    }

    /* Swapping the two items in the artwork's body swaps their paint on every page. */
    static const char swapped[] = "\\page(p,width:8in,height:10in,decorations:[base])\r\n"
                                  "\\page(q,width:8in,height:10in,decorations:[base])\r\n"
                                  "\\artwork(base){\r\n"
                                  "\\frame(folio,x:1in,y:9in,width:6in,height:1in){F}\r\n"
                                  "\\frame(header,x:1in,y:0in,width:6in,height:1in){H}\r\n"
                                  "}\r\n";
    CHECK(prepare(&f, swapped));
    CHECK(build_named_files(&f, swapped, &r) && r.result);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.copy_count == 4);
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_publishing_copy copy = litryn_publishing_copy_at(r.result, i);
        const size_t item = copy.text->item;
        CHECK(copy.page == i / 2 && !strcmp(v.furniture[item].id, item ? "header" : "folio"));
        CHECK(litryn_publishing_frame_at(r.result, copy.frame).paint == 1 + item);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS decorations repeat artwork text read-only on each page, in artwork order");
    return true;
}

static bool graphic_declarations(void)
{
    const char *prefix = "\n"
                         "\\page(p,width:8in,height:10in,bleed:0in){\n"
                         "  \\rectangle(x:1in,y:2in,width:3in,height:4in,fill:(r:0,g:128,b:255))\n"
                         "  \\line(x:3in,y:4in,to:(x:-2in,y:-3in),stroke:(paint:(r:255,g:64,b:0),"
                         "width:1pt))\n"
                         "}\n"
                         "\n"
                         "\n"
                         "\n"
                         "\n"
                         "\n";
    fixture f = {0};
    CHECK(prepare(&f, prefix));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 2);
    CHECK(v.graphics[0].kind == LITRYN_PUBLISHING_RECTANGLE && v.graphics[0].rgb[1] == 128 &&
          v.graphics[0].paints == LITRYN_PUBLISHING_FILLED);
    /* A line holds its `to:` as written, in its own coordinates (LANGUAGE §12). */
    CHECK(v.graphics[1].kind == LITRYN_PUBLISHING_LINE && v.graphics[1].page == 0 &&
          v.graphics[1].paints == LITRYN_PUBLISHING_STROKED &&
          v.graphics[1].lengths[2].absolute.negative &&
          v.graphics[1].lengths[2].absolute.numerator == 2 && v.graphics[1].rgb[1] == 64);
    const size_t sites = memory.attempts;
    litryn_publishing_report_destroy(&r);
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_publishing_report sentinel = {.outcome = LITRYN_PUBLISHING_CYCLE};
        CHECK(built(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                                      (litryn_source_id){91}, f.authored, NULL,
                                                      NULL, &sentinel),
                    &sentinel) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(sentinel.outcome == LITRYN_PUBLISHING_CYCLE && !sentinel.result &&
              !memory.live_count && !memory.metadata_error);
    }
    destroy(&f);

    const struct
    {
        const char *from, *to;
        litryn_publishing_outcome expected;
    } cases[] = {
        {"r:0", "r:256", LITRYN_PUBLISHING_UNSUPPORTED}, /* The colour hint, at the channel. */
        {"r:0", "r:1/2", LITRYN_PUBLISHING_UNSUPPORTED},
        {"fill:(r:0,g:128,b:255)", "fill:(r:0,g:128,b:255,a:128)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"width:3in", "width:0in", LITRYN_PUBLISHING_GEOMETRY},
        {"height:4in", "height:-4in", LITRYN_PUBLISHING_GEOMETRY},
        {"to:(x:-2in", "to:(x:-7in", LITRYN_PUBLISHING_READY}, /* A line may leave the page. */
        {"to:(x:-2in", "to:(x:0in", LITRYN_PUBLISHING_READY},  /* And run straight up. */
        {"to:(x:-2in,y:-3in)", "to:(x:0in,y:0in)", LITRYN_PUBLISHING_GEOMETRY}, /* Not to itself. */
        {"x:1in", "x:-1in", LITRYN_PUBLISHING_READY},              /* And a shape start off it. */
        {"width:1pt", "width:0pt", LITRYN_PUBLISHING_UNSUPPORTED}, /* A line width is positive. */
        /* Every option is required where nothing else means anything (LANGUAGE §12). */
        {"width:3in,", "", LITRYN_PUBLISHING_UNSUPPORTED},
        {"to:(x:-2in,y:-3in),", "", LITRYN_PUBLISHING_UNSUPPORTED},
        {"to:(x:-2in,y:-3in)", "to:(x:-2in)", LITRYN_PUBLISHING_STRUCTURE},
        /* Paint (LANGUAGE §5): none paints nothing; every line may be a gradient, a whole
         * stroke, a box's edge and a named line alike. */
        {"fill:(r:0,g:128,b:255)", "fill:none", LITRYN_PUBLISHING_READY},
        {"fill:(r:0,g:128,b:255)", "fill:none,stroke:none", LITRYN_PUBLISHING_READY},
        {"fill:(r:0,g:128,b:255)", "stroke:(r:0,g:128,b:255)", LITRYN_PUBLISHING_READY},
        {"stroke:(paint:(r:255,g:64,b:0),width:1pt)", "stroke:(width:2pt)",
         LITRYN_PUBLISHING_READY},
        {"stroke:(paint:(r:255,g:64,b:0),width:1pt)", "stroke:\\linear-gradient([black,white])",
         LITRYN_PUBLISHING_READY},
        {"stroke:(paint:(r:255,g:64,b:0)", "stroke:(paint:\\radial-gradient([black,white])",
         LITRYN_PUBLISHING_READY},
        {"fill:(r:0,g:128,b:255)", "stroke:\\linear-gradient([black,white],angle:45deg)",
         LITRYN_PUBLISHING_READY},
        {"fill:(r:0,g:128,b:255)", "stroke:(top:\\linear-gradient([black,white]))",
         LITRYN_PUBLISHING_READY},
        {"\\page(p", "\\let(fine-rule:(paint:\\linear-gradient([black,white])))\n\\page(p",
         LITRYN_PUBLISHING_READY},
        /* A line's record takes its parts; a text line's offset is no stroke's. */
        {"stroke:(paint", "stroke:(dash:[1pt],paint", LITRYN_PUBLISHING_READY},
        {"stroke:(paint", "stroke:(offset:1pt,paint", LITRYN_PUBLISHING_UNSUPPORTED},
        /* A drawn shape has no id, kind or colour, and a line no fill or area: all unknown. */
        {"\\line(x", "\\line(id:rule,x", LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\rectangle(x", "\\rectangle(kind:rectangle,x", LITRYN_PUBLISHING_UNSUPPORTED},
        {"fill:(r:0", "color:(r:0", LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\line(x", "\\line(fill:(r:1,g:2,b:3),x", LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\line(x", "\\line(page:p,x", LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\line(x", "\\line(z:1,x", LITRYN_PUBLISHING_UNSUPPORTED},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char changed[2048];
        const char *at = strstr(prefix, cases[i].from);
        CHECK(at);
        size_t n = (size_t)(at - prefix);
        memcpy(changed, prefix, n);
        strcpy(changed + n, cases[i].to);
        strcpy(changed + n + strlen(cases[i].to), at + strlen(cases[i].from));
        CHECK(outcome(changed, cases[i].expected));
    }

    /* An ellipse takes a rectangle's box and paint; a line's end and `kind:` are no options of
     * it, and its box is required. `\\graphic` is no command. */
    static const struct
    {
        const char *body;
        litryn_publishing_outcome expected;
    } ellipses[] = {
        {"\\ellipse(x:0in,y:0in,width:2in,height:1in,fill:\\linear-gradient([black,white]),"
         "stroke:(paint:black,width:2pt))",
         LITRYN_PUBLISHING_READY},
        {"\\ellipse(area:page,stroke:(r:1,g:2,b:3))", LITRYN_PUBLISHING_READY},
        {"\\ellipse(x:0in,y:0in,width:2in)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\ellipse(x:0in,y:0in,width:2in,height:0in)", LITRYN_PUBLISHING_GEOMETRY},
        {"\\ellipse(x:0in,y:0in,width:2in,height:1in,to:(x:1in,y:1in))",
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\ellipse(x:0in,y:0in,width:2in,height:1in,kind:ellipse)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\graphic(kind:ellipse,x:0in,y:0in,width:2in,height:1in,color:(r:1,g:2,b:3))",
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\line(x:0in,y:0in,to:(x:1in,y:1in),stroke:(paint:black,width:1pt,dash:[1pt]))",
         LITRYN_PUBLISHING_READY},
        {"\\line(x:0in,y:0in,to:(x:1in,y:1in),stroke:(paint:black,position:inside))",
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\line(x:0in,y:0in,to:1in)", LITRYN_PUBLISHING_STRUCTURE},
    };

    for (size_t i = 0; i < sizeof(ellipses) / sizeof(ellipses[0]); ++i)
    {
        char changed[1024];
        CHECK(snprintf(changed, sizeof(changed), "\\page(p,width:8in,height:10in){%s}\n",
                       ellipses[i].body) > 0);
        CHECK(outcome(changed, ellipses[i].expected));
    }
    return true;
}

static litryn_publishing_graphic graphic_request(void)
{
    litryn_publishing_graphic g = {.page_id = "p1", .kind = LITRYN_PUBLISHING_LINE};
    for (size_t i = 0; i < 5; ++i)
    {
        g.lengths[i] = (litryn_quantity_length){.absolute = {1, 1, false}, .em = {0, 1, false}};
    }
    g.lengths[2].absolute.negative = true;
    return g;
}

/* An existing drawn shape's key: `#N`, its node in this revision (it has no id). */
/* A request's key, `#N`, in one of a few places that outlast the request using it. */
static const char *node_key(size_t node)
{
    static char keys[8][24];
    static size_t next;
    char *key = keys[next++ % 8];
    snprintf(key, sizeof(keys[0]), "#%zu", node);
    return key;
}

static const char *graphic_key(const litryn_publishing_view *v, size_t graphic)
{
    return node_key(v->graphics[graphic].node);
}

static bool graphic_mutations(void)
{
    const char *prefix = "\xef\xbb\xbf-- preserved\r\n";
    const char *first = "\\page(p1,width:8in,height:10in,bleed:0in)\r\n";
    const char *second = "\\page(p2,width:8in,height:10in,bleed:0in)\r\n";
    /* No graphic, one on a page written in a paginate's text, one, and two with a gap. */
    const char *const sequences[] = {
        "",
        "\r\n"
        "\\paginate(t,width:8in,height:10in){T\r\n"
        "\r\n"
        "\\page(w){\r\n"
        "  "
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))\r\n"
        "}\r\n"
        "\r\n"
        "U}\r\n",
        "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
        "  \\rectangle(x:0in,y:0in,width:1in,height:1in,"
        "fill:(r:0,g:0,b:0))\r\n"
        "}\r\n",
        "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
        "  \\rectangle(x:0in,y:0in,width:1in,height:1in,"
        "fill:(r:0,g:0,b:0))\r\n"
        "  -- preserve gap\r\n"
        "  \\rectangle(x:0in,y:0in,width:1in,height:1in,"
        "fill:(r:0,g:0,b:0))\r\n"
        "}\r\n"};
    for (size_t variant = 0; variant < 4; ++variant)
    {
        char original[4096];
        CHECK(snprintf(original, sizeof(original), "%s%s%s%s", prefix, variant < 2 ? first : "",
                       variant < 2 ? second : sequences[variant],
                       variant < 2 ? sequences[variant] : second) > 0);
        fixture f = {0};
        CHECK(prepare(&f, original));
        litryn_publishing_report r;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        litryn_publishing_graphic request = graphic_request();
        char bytes[2048];
        memset(bytes, '!', sizeof(bytes));
        litryn_publishing_graphic_plan plan = {.count = 99};
        CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                             LITRYN_PUBLISHING_GRAPHIC_CREATE, &request, bytes, 1,
                                             &plan, true, LITRYN_FORM_EXACT) == LITRYN_ERROR_LIMIT);
        CHECK(plan.count == 99 && bytes[0] == '!');
        CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 2,
                                             LITRYN_PUBLISHING_GRAPHIC_CREATE, &request, bytes,
                                             sizeof(bytes), &plan, true,
                                             LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan.count == 99 && bytes[0] == '!');
        CHECK(litryn_publishing_graphic_edit(
                  r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_GRAPHIC_CREATE,
                  &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
              plan.count == 1);
        CHECK(plan.edits[0].delete_length == 0 && plan.edits[0].insert == bytes);
        CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        char created[4096];
        const size_t length = litryn_source_length(f.source);
        CHECK(length < sizeof(created) &&
              litryn_source_copy(f.source, 2, 0, length, created) == LITRYN_OK);
        created[length] = 0;
        CHECK(!memcmp(created, original, 3) && holds(created, "-- preserved\r\n"));
        CHECK(outcome(created, LITRYN_PUBLISHING_READY));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
        CHECK(prepare(&f, created));
        CHECK(build_named_files(&f, created, &r) && r.result);
        /* The new line is the one line: its `#N` names it now. */
        litryn_publishing_view made;
        CHECK(litryn_publishing_get(r.result, &made) == LITRYN_OK);
        for (size_t k = 0; k < made.graphic_count; ++k)
        {
            if (made.graphics[k].kind == LITRYN_PUBLISHING_LINE)
            {
                request.id = graphic_key(&made, k);
            }
        }
        CHECK(request.id[0] == '#');
        CHECK(litryn_publishing_graphic_edit(
                  r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_GRAPHIC_UPDATE,
                  &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
              !plan.count);
        request.page_id = "p2";
        request.rgb[1] = 200;
        request.lengths[0].absolute.numerator = 2;
        CHECK(litryn_publishing_graphic_edit(
                  r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_GRAPHIC_UPDATE,
                  &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
              plan.count == 2); /* Its declaration leaves p1 and arrives in p2's body. */
        for (size_t i = 1; i < plan.count; ++i)
        {
            CHECK(plan.edits[i - 1].start < plan.edits[i].start);
        }
        CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        char changed[4096];
        size_t n = litryn_source_length(f.source);
        CHECK(n < sizeof(changed) && litryn_source_copy(f.source, 2, 0, n, changed) == LITRYN_OK);
        changed[n] = 0;
        CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
        CHECK(holds(changed, "\\page(p2,width:8in,height:10in,bleed:0in){\r\n  "
                             "\\line(x:144pt,y:72pt,to:(x:-72pt,y:72pt),") &&
              holds(changed, "stroke:(paint:(r:0,g:200,b:0),width:72pt)"));
        CHECK(!memcmp(changed, original, 3) && holds(changed, "-- preserved\r\n"));
        if (variant == 3)
        {
            CHECK(holds(changed, "-- preserve gap\r\n"));
        }
        litryn_publishing_report_destroy(&r);
        destroy(&f);
        CHECK(prepare(&f, changed));
        CHECK(build_named_files(&f, changed, &r) && r.result);
        /* Delete an older object in one variant, the one rectangle; otherwise the new line. */
        CHECK(litryn_publishing_get(r.result, &made) == LITRYN_OK);
        for (size_t k = 0; k < made.graphic_count; ++k)
        {
            if (made.graphics[k].kind ==
                (variant == 2 ? LITRYN_PUBLISHING_RECTANGLE : LITRYN_PUBLISHING_LINE))
            {
                request.id = graphic_key(&made, k);
            }
        }
        CHECK(tree_apply(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, request.id));
        n = litryn_source_length(f.source);
        CHECK(n < sizeof(changed) && litryn_source_copy(f.source, 2, 0, n, changed) == LITRYN_OK);
        changed[n] = 0;
        CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
        CHECK(strstr(changed, variant == 2 ? "\\rectangle" : "\\line") == NULL);
        if (variant == 3)
        {
            CHECK(holds(changed, "-- preserve gap\r\n"));
        }
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    return true;
}

static bool graphic_comments_and_deletion(void)
{
    const char source[] = "\xef\xbb\xbf-- pre\r\n"
                          "\r\n"
                          "\r\n"
                          "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                          "  \\rectangle(x:1in\n-- value\r\n"
                          "+ 0in,y:1in,width:1in,height:1in,fill:(r:0,g:0,b:0))\r\n"
                          "\r\n"
                          "  -- gap\r\n"
                          "  "
                          "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:0,g:0,b:0))\r\n"
                          "}\r\n"
                          "\r\n";
    fixture f = {0};
    CHECK(prepare(&f, source));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 2);
    litryn_publishing_graphic g = v.graphics[0];
    g.id = graphic_key(&v, 0);
    litryn_publishing_graphic_plan plan = {.count = 99};
    char bytes[2048];
    memset(bytes, '!', sizeof(bytes));
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 0 && bytes[0] == '!');
    for (unsigned variant = 0; variant < 6; ++variant)
    {
        g = v.graphics[0];
        g.id = graphic_key(&v, 0);
        if (variant == 0)
        {
            g.lengths[0].absolute.numerator = 2;
        }
        if (variant == 1)
        {
            g.rgb[2] = 256;
        }
        if (variant == 2)
        {
            g.kind = LITRYN_PUBLISHING_LINE;
        }
        if (variant == 3)
        {
            g.page_id = "absent";
        }
        if (variant == 4)
        {
            g.lengths[2].absolute.negative = true;
        }
        if (variant == 5)
        {
            g.lengths[3].absolute.denominator = 0;
        }
        plan.count = 99;
        CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                             LITRYN_PUBLISHING_GRAPHIC_UPDATE, &g, bytes,
                                             sizeof(bytes), &plan, true,
                                             LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan.count == 99 && bytes[0] == '!');
    }
    g = v.graphics[0];
    g.id = graphic_key(&v, 0);
    g.rgb[0] = 255;
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 1);
    CHECK(plan.edits[0].start == (size_t)(strstr(source, "r:0") - source) + 2 &&
          plan.edits[0].delete_length == 1 && plan.edits[0].insert_length == 3 &&
          !memcmp(plan.edits[0].insert, "255", 3));
    /* Delete an explicitly chosen whole declaration, preserving its gap comment
     * and the other declaration exactly. */
    CHECK(tree_apply(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, g.id));
    char actual[2048];
    const size_t n = litryn_source_length(f.source);
    CHECK(n < sizeof(actual) && litryn_source_copy(f.source, 2, 0, n, actual) == LITRYN_OK);
    actual[n] = 0;
    CHECK(outcome(actual, LITRYN_PUBLISHING_READY));
    CHECK(holds(actual, "bleed:0in){\r\n\r\n  -- gap\r\n  \\rectangle(x:1in,"
                        "y:1in,width:1in,height:1in,fill:(r:0,g:0,b:0))\r\n}\r\n") &&
          !strstr(actual, "-- value"));
    CHECK(!memcmp(source, actual, 3) && holds(actual, "-- pre\r\n"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool graphic_maximum_update(void)
{
    const char prefix[] = "\xef\xbb\xbf-- exact\r\n"
                          "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                          "  \\line(";
    const char tail[] = ")\r\n"
                        "}\r\n"
                        "\\page(p2,width:8in,height:10in,bleed:0in)\r\n";
    const char fields[] = "\n-- stacking\r\nto:(y:2in,x:2in),stroke:(paint:(b:0, r:0,g:0),"
                          "width:1in),y:1in,x:1in";
    const char expected_fields[] = "\n-- stacking\r\nto:(y:7in,x:6in),stroke:(paint:(b:33, "
                                   "r:11,g:22),width:0.125in),y:5in,x:4in";
    /* The same values on another page: the changed declaration moves, its comment with it.
     * Lines ending in the document newline take the new body indent; a lone LF does not. */
    const char moved[] = "\xef\xbb\xbf-- exact\r\n"
                         "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                         "}\r\n"
                         "\\page(p2,width:8in,height:10in,bleed:0in){\r\n"
                         "  \\line(\n"
                         "-- stacking\r\n"
                         "  to:(y:7in,x:6in),stroke:(paint:(b:33, r:11,g:22),"
                         "width:0.125in),y:5in,x:4in)\r\n"
                         "}\r\n";
    char source[2048], expected[2048], actual[2048], bytes[2048];
    CHECK(snprintf(source, sizeof(source), "%s%s%s", prefix, fields, tail) > 0);
    CHECK(snprintf(expected, sizeof(expected), "%s%s%s", prefix, expected_fields, tail) > 0);
    fixture f = {0};
    CHECK(prepare(&f, source));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 1);
    litryn_publishing_graphic g = v.graphics[0];
    g.id = graphic_key(&v, 0);
    /* A line's lengths 2 and 3 are its end, `to:`. */
    const litryn_quantity_rational values[] = {
        {4, 1, false}, {5, 1, false}, {6, 1, false}, {7, 1, false}, {1, 8, false}};
    for (size_t i = 0; i < 5; ++i)
    {
        g.lengths[i].absolute = values[i];
    }
    g.rgb[0] = 11;
    g.rgb[1] = 22;
    g.rgb[2] = 33;
    litryn_publishing_graphic_plan plan;
    g.page_id = "p2";
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 2);
    fixture other = {0};
    CHECK(prepare(&other, source));
    CHECK(litryn_source_apply(other.source, 1, plan.edits, plan.count) == LITRYN_OK);
    const size_t moved_size = litryn_source_length(other.source);
    CHECK(moved_size < sizeof(actual) &&
          litryn_source_copy(other.source, 2, 0, moved_size, actual) == LITRYN_OK);
    actual[moved_size] = 0;
    CHECK(same(actual, moved) && outcome(actual, LITRYN_PUBLISHING_READY));
    destroy(&other);
    g.page_id = "p1";
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 8);
    for (size_t i = 1; i < plan.count; ++i)
    {
        CHECK(plan.edits[i - 1].start < plan.edits[i].start);
    }
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    const size_t n = litryn_source_length(f.source);
    CHECK(n < sizeof(actual) && litryn_source_copy(f.source, 2, 0, n, actual) == LITRYN_OK);
    actual[n] = 0;
    CHECK(same(actual, expected) && outcome(actual, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

/* A new image is asked for with no key: an image has no id (LANGUAGE §3). */
#define REQUEST_FILE "images/1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a.png"

static litryn_publishing_image image_request(void)
{
    litryn_publishing_image image = {.page_id = "p1",
                                     .specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
    for (size_t i = 0; i < 4; ++i)
    {
        image.lengths[i] = (litryn_quantity_length){.absolute = {1, 1, false}, .em = {0, 1, false}};
    }
    memset(image.digest, 0x1a, sizeof(image.digest));
    return image;
}

/* An existing image's key: `#N`, its node in this revision. */
static const char *image_key(const litryn_publishing_view *v, size_t image)
{
    return node_key(v->images[image].node);
}

/* Natural size is no length at all: a new image writes x and y only, and removing the one length
 * an image has writes it back to its natural size. */
static bool image_natural_size(void)
{
    const char text[] = "\\page(p1,width:8in,height:10in){\n"
                        "  \\image(\"images/zero.png\",x:1in,y:1in,width:1in)\n"
                        "}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r;
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.image_count == 1);
    char bytes[2048];
    litryn_publishing_image_plan plan;
    /* The same bytes: the file this document already names for them. */
    litryn_publishing_image created = image_request();
    memcpy(created.digest, v.images[0].digest, sizeof(created.digest));
    created.specified = 0;
    created.lengths[0].absolute.numerator = 2;
    created.lengths[1].absolute.numerator = 3;
    CHECK(litryn_publishing_image_edit(
              r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_CREATE,
              &created, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 1);
    char inserted[1024];
    CHECK(plan.edits[0].insert_length < sizeof(inserted));
    memcpy(inserted, plan.edits[0].insert, plan.edits[0].insert_length);
    inserted[plan.edits[0].insert_length] = 0;
    CHECK(!plan.acquired[0]);
    CHECK(holds(inserted, "\\image(\"images/zero.png\",x:144pt,y:216pt)") &&
          !strstr(inserted, "width") && !strstr(inserted, "height"));
    /* Its one length removed: natural size, the rest exactly as written. */
    litryn_publishing_image natural = v.images[0];
    natural.id = image_key(&v, 0);
    natural.page_id = "p1";
    natural.specified = 0;
    CHECK(litryn_publishing_image_edit(
              r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_UPDATE,
              &natural, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 1);
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    char after[512];
    const size_t n = litryn_source_length(f.source);
    CHECK(n < sizeof(after) && litryn_source_copy(f.source, 2, 0, n, after) == LITRYN_OK);
    after[n] = 0;
    if (strcmp(after, "\\page(p1,width:8in,height:10in){\n"
                      "  \\image(\"images/zero.png\",x:1in,y:1in)\n"
                      "}\n"))
    {
        fprintf(stderr, "natural size wrote:\n%s\n", after);
        return false;
    }
    CHECK(outcome(after, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS an image at its natural size writes no length");
    return true;
}

static bool image_mutations(void)
{
    const char head[] = "\xef\xbb\xbf-- exact\r\n"
                        "\\page(p1,width:8in,height:10in,bleed:0in){\r\n";
    const char tail[] = "}\r\n"
                        "\\page(p2,width:8in,height:10in,bleed:0in)\r\n";
    const char old[] = "  \\image(\"images/zero.png\","
                       "x:1in,y:1in,width:1in)\r\n";
    /* No image, one image, and two images separated by a comment line. */
    for (size_t variant = 0; variant < 3; ++variant)
    {
        char original[2048];
        CHECK(snprintf(original, sizeof(original), "%s%s%s", head, variant ? old : "", tail) > 0);
        if (variant == 2)
        {
            CHECK(snprintf(original, sizeof(original), "%s%s  -- gap\r\n%s%s", head, old, old,
                           tail) > 0);
        }
        fixture f = {0};
        CHECK(prepare(&f, original));
        litryn_publishing_report r;
        CHECK(build_named_files(&f, original, &r) && r.result);
        litryn_publishing_image request = image_request();
        litryn_publishing_image_plan plan = {.count = 99};
        char bytes[2048];
        memset(bytes, '!', sizeof(bytes));
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                           LITRYN_PUBLISHING_IMAGE_CREATE, &request, bytes, 1,
                                           &plan, true, LITRYN_FORM_EXACT) == LITRYN_ERROR_LIMIT);
        CHECK(plan.count == 99 && bytes[0] == '!');
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 2,
                                           LITRYN_PUBLISHING_IMAGE_CREATE, &request, bytes,
                                           sizeof(bytes), &plan, true,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan.count == 99 && bytes[0] == '!');
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){92}, 1,
                                           LITRYN_PUBLISHING_IMAGE_CREATE, &request, bytes,
                                           sizeof(bytes), &plan, true,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan.count == 99 && bytes[0] == '!');
        CHECK(litryn_publishing_image_edit(
                  r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_CREATE,
                  &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
              plan.count == 1); /* In its page's body, naming the path given its new bytes. */
        CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
        char created[4096];
        const size_t n = litryn_source_length(f.source);
        CHECK(n < sizeof(created) && litryn_source_copy(f.source, 2, 0, n, created) == LITRYN_OK);
        created[n] = 0;
        CHECK(outcome(created, LITRYN_PUBLISHING_READY));
        CHECK(!memcmp(created, original, 3) && holds(created, "-- exact\r\n"));
        /* The new image names its file first: the path the editor gives its bytes. It has no
         * id: it is the last image of the next revision, by its node. */
        CHECK(holds(created, "\\image(\"" REQUEST_FILE "\",x:") && !strstr(created, "id:"));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
        CHECK(prepare(&f, created));
        CHECK(build_named_files(&f, created, &r) && r.result);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.image_count == variant + 1);
        memset(bytes, '!', sizeof(bytes));
        /* The same request, for the bytes now at the path it wrote. */
        litryn_publishing_image held = request;
        held.id = image_key(&v, variant);
        unsigned char png[PNG_FIXTURE_BYTES];
        const size_t png_length = png_fixture(8, 6, 0, 0, 2, png);
        CHECK(litryn_resource_digest(png, png_length, held.digest) == LITRYN_OK);
        CHECK(litryn_publishing_image_edit(
                  r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_UPDATE,
                  &held, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
              !plan.count && bytes[0] == '!');
        /* A key never creates. */
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                           LITRYN_PUBLISHING_IMAGE_CREATE, &held, bytes,
                                           sizeof(bytes), &plan, true,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !plan.count && bytes[0] == '!');
        CHECK(tree_apply(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, held.id));
        const size_t after = litryn_source_length(f.source);
        CHECK(after < sizeof(created) &&
              litryn_source_copy(f.source, 2, 0, after, created) == LITRYN_OK);
        created[after] = 0;
        CHECK(outcome(created, LITRYN_PUBLISHING_READY) && !strstr(created, "1a1a1a1a1a1a1a1a"));
        CHECK(holds(created, "-- exact\r\n") && !memcmp(created, original, 3));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    return true;
}

static litryn_quantity_length sixteenths(int n)
{
    litryn_u64 magnitude = (litryn_u64)(n < 0 ? -n : n);
    litryn_u64 d = 16;
    while (d > 1 && !(magnitude & 1u))
    {
        magnitude /= 2;
        d /= 2;
    }
    return (litryn_quantity_length){.absolute = {magnitude, d, n < 0}, .em = {0, 1, false}};
}

/* x, y, width and height in sixteenths of an inch. All eight grips, the
 * fixed opposite edge after a crossing, both modifiers and a line's ends. */
static bool free_grips(void)
{
    static const struct
    {
        litryn_publishing_free_kind kind;
        size_t grip;
        int dx, dy;
        int box[4];
    } cases[] = {
        {LITRYN_PUBLISHING_FREE_BOX, 0, 8, -4, {24, 28, 64, 32}},
        {LITRYN_PUBLISHING_FREE_BOX, 1, 8, 0, {24, 32, 56, 32}},
        {LITRYN_PUBLISHING_FREE_BOX, 2, 8, 0, {16, 32, 72, 32}},
        {LITRYN_PUBLISHING_FREE_BOX, 4, 0, 4, {16, 36, 64, 28}},
        {LITRYN_PUBLISHING_FREE_BOX, 8, 0, 4, {16, 32, 64, 36}},
        {LITRYN_PUBLISHING_FREE_BOX, 5, 8, 4, {24, 36, 56, 28}},
        {LITRYN_PUBLISHING_FREE_BOX, 6, 8, 4, {16, 36, 72, 28}},
        {LITRYN_PUBLISHING_FREE_BOX, 9, 8, 4, {24, 32, 56, 36}},
        {LITRYN_PUBLISHING_FREE_BOX, 10, 8, 4, {16, 32, 72, 36}},
        {LITRYN_PUBLISHING_FREE_BOX, 5, 80, 40, {80, 64, 16, 8}},
        {LITRYN_PUBLISHING_FREE_BOX, 10, -80, -40, {0, 24, 16, 8}},
        {LITRYN_PUBLISHING_FREE_BOX, 5 | 16, 8, 4, {24, 36, 48, 24}},
        {LITRYN_PUBLISHING_FREE_BOX, 5 | 32, -8, 4, {8, 28, 72, 36}},
        {LITRYN_PUBLISHING_FREE_BOX, 2 | 48, -40, 0, {40, 44, 16, 8}},
        {LITRYN_PUBLISHING_FREE_SCALE, 1, 8, 0, {24, 34, 56, 28}},
        {LITRYN_PUBLISHING_FREE_SCALE, 8, 0, 8, {8, 32, 80, 40}},
        {LITRYN_PUBLISHING_FREE_LINE, 5, 8, -4, {24, 28, 56, 36}},
        {LITRYN_PUBLISHING_FREE_LINE, 10 | 32, 10, 0, {16, 32, 72, 36}},
        {LITRYN_PUBLISHING_FREE_LINE, 5 | 48, 10, 0, {24, 36, 48, 24}},
    };

    const litryn_quantity_length initial[4] = {sixteenths(16), sixteenths(32), sixteenths(64),
                                               sixteenths(32)};
    litryn_quantity_length box[4];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        memcpy(box, initial, sizeof(box));
        const litryn_quantity_length delta[2] = {sixteenths(cases[i].dx), sixteenths(cases[i].dy)};
        CHECK(litryn_publishing_free_drag(cases[i].grip, cases[i].kind, delta, box) == LITRYN_OK);
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_quantity_rational q = sixteenths(cases[i].box[k]).absolute;
            CHECK(litryn_quantity_length_valid(box[k]) && !box[k].em.numerator &&
                  box[k].absolute.negative == q.negative &&
                  box[k].absolute.numerator == q.numerator &&
                  box[k].absolute.denominator == q.denominator);
        }
    }
    const size_t invalid[] = {3, 12, 16, 32, 64, SIZE_MAX};
    memcpy(box, initial, sizeof(box));
    const litryn_quantity_length delta[2] = {sixteenths(-65), sixteenths(1)};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        CHECK(litryn_publishing_free_drag(invalid[i], LITRYN_PUBLISHING_FREE_BOX, delta, box) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_publishing_free_drag(2, LITRYN_PUBLISHING_FREE_BOX, delta, box) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_free_drag(10, LITRYN_PUBLISHING_FREE_LINE, delta, box) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_free_drag(6, LITRYN_PUBLISHING_FREE_LINE, delta, box) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_quantity_length flat[2] = {sixteenths(1), sixteenths(-32)};
    CHECK(litryn_publishing_free_drag(10, LITRYN_PUBLISHING_FREE_BOX, flat, box) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_free_drag(0, (litryn_publishing_free_kind)99, delta, box) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_quantity_length large[2] = {sixteenths(16), sixteenths(16)};
    large[1].absolute.numerator = UINT64_MAX;
    CHECK(litryn_publishing_free_drag(0, LITRYN_PUBLISHING_FREE_BOX, large, box) ==
          LITRYN_ERROR_LIMIT);
    for (size_t i = 0; i < 4; ++i)
    {
        bool equal = false;
        const litryn_quantity before = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = initial[i]};
        const litryn_quantity after = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = box[i]};
        CHECK(litryn_quantity_equal(before, after, &equal) == LITRYN_OK && equal);
    }
    return true;
}

static bool copy_image(void)
{
    static const char head[] = "\\page(p,width:8in,height:10in){\r\n";
    static const char options[] = "height:2in, -- keep\r\n    alt:\"A river\")";
    static const char picture[] = "\\image(\"images/zero.png\",x:1in,y:1in,";
    static const char copy[] = "\\image(\"images/zero.png\",x:1.25in,y:1.25in,";
    const char *wraps[] = {"", "\\group(width:2in,height:1in,fit:cover){",
                           "\\group(width:2in,height:1in,clip:bounds){",
                           "\\group(width:2in,height:1in,clip:bounds,layer:notes){",
                           "\\group(arrange:row){\\group(width:2in,height:1in,clip:bounds){"};
    for (size_t i = 0; i < sizeof(wraps) / sizeof(wraps[0]); ++i)
    {
        char original[512];
        char expected[1024];
        char changed[1024];
        const char *end = i == 4 ? "}}" : i ? "}" : "";
        const char *layers =
            i == 3 ? "\\document(layers:[art,notes],default-layer:art,non-printing:[notes])\r\n"
                   : "";
        CHECK(snprintf(original, sizeof(original), "%s%s  %s%s%s%s\r\n}\r\n", layers, head,
                       wraps[i], picture, options, end) > 0);
        CHECK(snprintf(expected, sizeof(expected), "%s  %s%s%s%s\r\n  %s%s\r\n}\r\n", head,
                       wraps[i], picture, options, end, copy, options) > 0);
        fixture f = {0};
        CHECK(prepare(&f, original));
        litryn_publishing_report r;
        CHECK(build_named_files(&f, original, &r) && r.result);
        const char *id = i == 4 ? "#2" : i ? "#1" : "#0";
        const litryn_quantity_length quarter = {.absolute = {1, 4, false}, .em = {0, 1, false}};
        const litryn_publishing_tree_request q = {.action = LITRYN_PUBLISHING_TREE_COPY,
                                                  .ids = &id,
                                                  .count = 1,
                                                  .dx = quarter,
                                                  .dy = quarter};
        litryn_publishing_arrange_plan plan;
        litryn_publishing_tree_refusal refusal;
        if (i >= 3)
        {
            CHECK(litryn_publishing_tree_action(litryn_allocator_system(), r.result, f.source,
                                                (litryn_source_id){91}, 1, &q, &plan,
                                                &refusal) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(refusal ==
                  (i == 3 ? LITRYN_PUBLISHING_TREE_LAYERED : LITRYN_PUBLISHING_TREE_COORDINATES));
            litryn_publishing_report_destroy(&r);
            destroy(&f);
            continue;
        }
        CHECK(litryn_publishing_tree_action(litryn_allocator_system(), r.result, f.source,
                                            (litryn_source_id){91}, 1, &q, &plan,
                                            &refusal) == LITRYN_OK);
        CHECK(plan.edits.length == 1 &&
              litryn_source_apply(f.source, 1, plan.edits.data, 1) == LITRYN_OK);
        litryn_publishing_arrange_plan_destroy(&plan);
        const size_t n = litryn_source_length(f.source);
        CHECK(n < sizeof(changed) && litryn_source_copy(f.source, 2, 0, n, changed) == LITRYN_OK);
        changed[n] = 0;
        CHECK(strcmp(changed, expected) == 0);
        CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    return true;
}

static bool image_update_and_refusal(void)
{
    const char prefix[] = "\xef\xbb\xbf-- exact\r\n"
                          "\\page(p2,width:8in,height:10in,bleed:0in)\r\n"
                          "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                          "  \\image(";
    const char fields[] = "\"images/zero.png\",\n-- gap\r\nheight:1in,y:1in,x:1in";
    /* New bytes rewrite the file the image names: the path the editor gives them. A width
     * replaces the height, which goes, and is written after the file. */
    const char expected_fields[] = "\"" REQUEST_FILE "\",\nwidth:4in,\n-- gap\r\n"
                                   "y:3in,x:2in)\r\n"
                                   "}";
    /* The same request naming another page moves the declaration to the end of that body. */
    const char moved[] = "\xef\xbb\xbf-- exact\r\n"
                         "\\page(p2,width:8in,height:10in,bleed:0in){\r\n"
                         "  \\image(\"" REQUEST_FILE "\",\nwidth:4in,\n"
                         "-- gap\r\n"
                         "  y:3in,x:2in)\r\n"
                         "}\r\n"
                         "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                         "}\r\n";
    char source[2048], expected[2048], actual[2048], bytes[2048];
    CHECK(snprintf(source, sizeof(source), "%s%s)\r\n}\r\n", prefix, fields) > 0);
    CHECK(snprintf(expected, sizeof(expected), "%s%s\r\n", prefix, expected_fields) > 0);
    fixture f = {0};
    CHECK(prepare(&f, source));
    litryn_publishing_report r;
    CHECK(build_named_files(&f, source, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.image_count == 1);
    litryn_publishing_image request = image_request();
    request.id = image_key(&v, 0);
    for (size_t i = 0; i < 4; ++i)
    {
        request.lengths[i].absolute.numerator = i + 2;
    }
    litryn_publishing_image_plan plan = {.count = 99};
    memset(bytes, '!', sizeof(bytes));
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        litryn_publishing_image bad = request;
        if (variant == 0)
        {
            bad.lengths[2].absolute.numerator = 0;
        }
        if (variant == 1)
        {
            bad.specified = LITRYN_PUBLISHING_IMAGE_HEIGHT_SET;
            bad.lengths[3].absolute.negative = true;
        }
        if (variant == 2)
        {
            bad.page_id = "missing";
        }
        if (variant == 3)
        {
            bad.id = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
        }
        if (variant == 4)
        {
            bad.lengths[1].absolute.denominator = 0;
        }
        if (variant == 5)
        {
            /* Both lengths are a group's box, never an image's. */
            bad.specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET | LITRYN_PUBLISHING_IMAGE_HEIGHT_SET;
        }
        if (variant == 6 || variant == 7)
        {
            /* An image has no id: a name reaches none, and no key is empty on update. */
            bad.id = variant == 6 ? "photo" : "";
        }
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                           LITRYN_PUBLISHING_IMAGE_UPDATE, &bad, bytes,
                                           sizeof(bytes), &plan, true,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
              plan.count == 99 && bytes[0] == '!');
    }
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_UPDATE, &request, bytes, 1, &plan,
                                       true, LITRYN_FORM_EXACT) == LITRYN_ERROR_LIMIT &&
          plan.count == 99 && bytes[0] == '!');
    CHECK(litryn_publishing_image_edit(
              r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_UPDATE,
              &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 5); /* x, y, the height gone, the file and the width after it. */
    for (size_t i = 1; i < plan.count; ++i)
    {
        CHECK(plan.edits[i - 1].start + plan.edits[i - 1].delete_length <= plan.edits[i].start);
    }
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    const size_t n = litryn_source_length(f.source);
    CHECK(n < sizeof(actual) && litryn_source_copy(f.source, 2, 0, n, actual) == LITRYN_OK);
    actual[n] = 0;
    if (strcmp(actual, expected))
    {
        fprintf(stderr, "image update wrote:\n%s\nexpected:\n%s\n", actual, expected);
    }
    CHECK(same(actual, expected) && outcome(actual, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    CHECK(prepare(&f, source));
    CHECK(build_named_files(&f, source, &r) && r.result);
    request.page_id = "p2";
    CHECK(litryn_publishing_image_edit(
              r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_UPDATE,
              &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          plan.count == 2); /* Removal and insertion. */
    CHECK(litryn_source_apply(f.source, 1, plan.edits, plan.count) == LITRYN_OK);
    const size_t moved_size = litryn_source_length(f.source);
    CHECK(moved_size < sizeof(actual) &&
          litryn_source_copy(f.source, 2, 0, moved_size, actual) == LITRYN_OK);
    actual[moved_size] = 0;
    if (strcmp(actual, moved))
    {
        fprintf(stderr, "image move wrote:\n%s\nexpected:\n%s\n", actual, moved);
    }
    CHECK(same(actual, moved) && outcome(actual, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* A comment inside the changed expression refuses; an equal value does not
     * rewrite it. Whole-record deletion remains an explicit source operation. */
    const char commented[] = "\xef\xbb\xbf-- pre\r\n"
                             "\r\n"
                             "\r\n"
                             "\\page(p1,width:8in,height:10in,bleed:0in){\r\n"
                             "  \\image(\"images/one.png\",x:1in\n-- keep\r\n"
                             "+ 0in,y:1in,width:1in)\r\n"
                             "  "
                             "\\image(\"images/two.png\",x:1in,y:1in,width:1in)\r\n"
                             "}\r\n"
                             "\r\n"
                             "-- gap\r\n"
                             "\r\n";
    CHECK(prepare(&f, commented));
    CHECK(build_named_files(&f, commented, &r) && r.result);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.image_count == 2);
    request = v.images[0];
    request.id = image_key(&v, 0);
    memset(bytes, '!', sizeof(bytes));
    CHECK(litryn_publishing_image_edit(
              r.result, f.source, (litryn_source_id){91}, 1, LITRYN_PUBLISHING_IMAGE_UPDATE,
              &request, bytes, sizeof(bytes), &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          !plan.count && bytes[0] == '!');
    request.lengths[0].absolute.numerator = 2;
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_UPDATE, &request, bytes,
                                       sizeof(bytes), &plan, true,
                                       LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !plan.count && bytes[0] == '!');
    /* The declaration only; the other image and the source around it stay. */
    CHECK(tree_apply(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, request.id));
    const size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(actual) &&
          litryn_source_copy(f.source, 2, 0, length, actual) == LITRYN_OK);
    actual[length] = 0;
    CHECK(outcome(actual, LITRYN_PUBLISHING_READY) && !strstr(actual, "images/one.png") &&
          holds(actual, "\\image(\"images/two.png\",x:1in") &&
          holds(actual, "}\r\n\r\n-- gap\r\n"));
    CHECK(!memcmp(actual, commented, 3) && holds(actual, "-- pre\r\n"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool shared_object_admission(bool with_image)
{
    char source[131072];
    const char prefix[] = "\\story(lede,through:[f1]){Text}\n"
                          "\n"
                          "\\artwork(base){\\frame(folio,x:1in,y:1in,width:1in,height:1in){Page}}\n"
                          "\\page(p1,width:8in,height:10in,bleed:0in){\n"
                          "  \\frame(f1,x:0in,y:0in,width:1in,height:1in)\n";
    strcpy(source, prefix);
    if (with_image)
    {
        strcat(source, "  \\image(\"images/r.png\",x:0in,y:0in,width:1in)\n");
    }
    size_t used = strlen(source);
    for (unsigned i = 0; i < (with_image ? 510u : 511u); ++i)
    {
        const int n = snprintf(source + used, sizeof(source) - used,
                               "  \\rectangle(x:%uin,y:0in,width:1in,"
                               "height:1in,fill:(r:0,g:0,b:0))\n",
                               i % 7);
        CHECK(n > 0 && (size_t)n < sizeof(source) - used);
        used += (size_t)n;
    }
    CHECK(used + 2 < sizeof(source));
    strcpy(source + used, "}\n");
    fixture f = {0};
    CHECK(prepare(&f, source));
    litryn_publishing_report r = {0};
    CHECK(build_named_files(&f, source, &r) && r.result);
    litryn_publishing_frame_create request = create_request();
    char bytes[2048];
    litryn_publishing_frame_plan plan = {.count = 99};
    const litryn_result capacity = litryn_publishing_create_frame(
        r.result, f.source, (litryn_source_id){91}, 1, &request, bytes, sizeof(bytes), &plan, true);
    const bool capacity_unchanged = plan.count == 99;
    request.id = "f1";
    plan.count = 99;
    const litryn_result duplicate = litryn_publishing_create_frame(
        r.result, f.source, (litryn_source_id){91}, 1, &request, bytes, sizeof(bytes), &plan, true);
    const bool duplicate_unchanged = plan.count == 99;
    plan.count = 99;
    const char *const base[] = {"base"};
    const litryn_result parent = litryn_publishing_owner_decorations(
        r.result, f.source, (litryn_source_id){91}, 1, "p1", base, 1, bytes, sizeof(bytes), &plan);
    fprintf(stderr, "shared object admission: capacity %d duplicate %d decorations %d\n", capacity,
            duplicate, parent);
    /* No object ceiling (DEVELOPMENT "No artificial limits"): the 513th object and a page's
     * decorations plan, and only the duplicate ID refuses. */
    CHECK(capacity == LITRYN_OK && !capacity_unchanged &&
          duplicate == LITRYN_ERROR_INVALID_ARGUMENT && duplicate_unchanged && parent == LITRYN_OK);
    litryn_publishing_graphic g = graphic_request();
    litryn_publishing_graphic_plan gplan = {.count = 99};
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &g, bytes, sizeof(bytes),
                                         &gplan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          gplan.count != 99);
    gplan.count = 99;
    /* A new drawn shape takes no name at all (LANGUAGE §3). */
    g.id = "shape";
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &g, bytes, sizeof(bytes),
                                         &gplan, true,
                                         LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
          gplan.count == 99);
    litryn_publishing_image image = image_request();
    litryn_publishing_image_plan image_plan = {.count = 99};
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_CREATE, &image, bytes, sizeof(bytes),
                                       &image_plan, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          image_plan.count != 99);
    image_plan.count = 99;
    /* A new image takes no name at all: one that another object has refuses as any does. */
    const char *const collisions[] = {"g0", "f1", "new_image"};
    for (size_t i = 0; i < 3; ++i)
    {
        image.id = collisions[i];
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                           LITRYN_PUBLISHING_IMAGE_CREATE, &image, bytes,
                                           sizeof(bytes), &image_plan, true,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
              image_plan.count == 99);
    }
    CHECK(litryn_source_revision(f.source) == 1 &&
          litryn_source_length(f.source) == strlen(source));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

static bool image_declarations(void)
{
    const char *text = "\n"
                       "\\page(p,width:8in,height:10in,bleed:0in){\n"
                       "  "
                       "\\image(\"images/one.png\",sha256:"
                       "\"685f859a5ad2fc0616c32a210731bd88910ce8629836e8f7206fa1473897164e\","
                       "x:1in,y:2in,width:3in)\n"
                       "}\n"
                       "\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    litryn_result built;
    CHECK(build_files(test_allocator_make(&memory), &f, text, NULL, &r, &built) &&
          built == LITRYN_OK && r.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(r.result, &view) == LITRYN_OK && view.image_count == 1);
    const litryn_publishing_image *im = view.images;
    CHECK(!im->id[0] && im->page == 0 && im->paint == 0);
    CHECK(im->specified == LITRYN_PUBLISHING_IMAGE_WIDTH_SET && im->resource == 0);
    /* Its file's header: 8 by 6 pixels at 72 ppi, so 3in wide is 2.25in tall. */
    CHECK(view.resources[0].pixels[0] == 8 && view.resources[0].pixels[1] == 6);
    litryn_quantity_length size[2];
    CHECK(litryn_publishing_image_size(im, &view.resources[0], size) == LITRYN_OK);
    CHECK(size[0].absolute.numerator == 3 && size[0].absolute.denominator == 1 &&
          size[1].absolute.numerator == 9 && size[1].absolute.denominator == 4);
    unsigned char held[32];
    unsigned char png[PNG_FIXTURE_BYTES];
    const size_t png_length = png_fixture(8, 6, 0, 0, 2, png);
    CHECK(litryn_resource_digest(png, png_length, held) == LITRYN_OK);
    CHECK(!memcmp(im->digest, held, sizeof(held)) && im->pinned);
    CHECK(im->file.length == 16 && im->pin.length == 66); /* "images/one.png" and its pin. */
    CHECK(view.resource_count == 1 && !strcmp(view.resources[0].path, "images/one.png") &&
          view.resources[0].pinned);
    const size_t attempts = memory.attempts;
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_publishing_report sentinel = {.outcome = LITRYN_PUBLISHING_CYCLE};
        CHECK(build_files(test_allocator_make(&memory), &f, text, NULL, &sentinel, &built) &&
              built == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!sentinel.result && sentinel.outcome == LITRYN_PUBLISHING_CYCLE &&
              !memory.live_count && !memory.metadata_error);
    }
    destroy(&f);

    const struct
    {
        const char *from, *to;
        litryn_publishing_outcome expected;
    } cases[] = {
        /* Fitting, alignment and clipping are a group's: fields an image does not have. */
        {"width:3in", "width:3in,fit:cover", LITRYN_PUBLISHING_UNSUPPORTED},
        {"width:3in", "width:3in,align:(x:0%)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"width:3in", "width:3in,clip:box", LITRYN_PUBLISHING_UNSUPPORTED},
        /* Its natural size, one length, or a refusal for two. */
        {",width:3in", "", LITRYN_PUBLISHING_READY},
        {"width:3in", "height:4in", LITRYN_PUBLISHING_READY},
        {"width:3in", "width:3in,height:4in", LITRYN_PUBLISHING_UNSUPPORTED},
        /* No file there: the image's located dependency. */
        {"\"images/one.png\"", "\"one.png\"", LITRYN_PUBLISHING_DEPENDENCY},
        {"\"images/one.png\"", "one", LITRYN_PUBLISHING_STRUCTURE},
        {"\"images/one.png\",", "", LITRYN_PUBLISHING_UNSUPPORTED},
        {"x:1in", "resource:one,x:1in", LITRYN_PUBLISHING_UNSUPPORTED},
        /* An image has no id (LANGUAGE §3). */
        {"x:1in", "id:photo,x:1in", LITRYN_PUBLISHING_UNSUPPORTED},
        {"685f859a5ad2fc06", "685f859a5ad2fc0g", LITRYN_PUBLISHING_UNSUPPORTED},
        {"685f859a5ad2fc06", "685F859a5ad2fc06", LITRYN_PUBLISHING_UNSUPPORTED},
        {"685f859a5ad2fc06", "785f859a5ad2fc06", LITRYN_PUBLISHING_DEPENDENCY},
        {"sha256:\"6", "sha256:\"\\u{36}", LITRYN_PUBLISHING_READY},
        {"sha256:\"685f859a5ad2fc0616c32a210731bd88910ce8629836e8f7206fa1473897164e\",", "",
         LITRYN_PUBLISHING_READY},
        {"x:1in", "page:p,x:1in", LITRYN_PUBLISHING_UNSUPPORTED},
        {"width:3in", "width:0in", LITRYN_PUBLISHING_GEOMETRY},
        {"x:1in", "x:-1in", LITRYN_PUBLISHING_READY}, /* An image may start off the page. */
        {"width:3in", "height:1em", LITRYN_PUBLISHING_GEOMETRY},
        {"width:3in", "width:1/2", LITRYN_PUBLISHING_GEOMETRY},
        {"width:3in", "width:3in,crop:(x:1,y:2)", LITRYN_PUBLISHING_UNSUPPORTED},
        {"width:3in", "z:7,width:3in", LITRYN_PUBLISHING_UNSUPPORTED},
        {"width:3in", "width:3in,codec:jpeg", LITRYN_PUBLISHING_UNSUPPORTED},
        /* Nor is a graphic's name ever an image's. */
        {"\\image(\"images/one.png\"",
         "\\rectangle(x:0in,y:0in,width:1in,height:1in,"
         "fill:(r:0,g:0,b:0))\n  \\image(\"images/one.png\"",
         LITRYN_PUBLISHING_READY},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char changed[2048];
        const char *at = strstr(text, cases[i].from);
        CHECK(at);
        const size_t n = (size_t)(at - text);
        memcpy(changed, text, n);
        strcpy(changed + n, cases[i].to);
        strcpy(changed + n + strlen(cases[i].to), at + strlen(cases[i].from));
        CHECK(outcome(changed, cases[i].expected));
    }
    puts("PASS source-owned PNG identity, natural size and one length, closed fields and "
         "allocation atomicity");
    return true;
}

/* Independently authored equivalent forms: no converter participates in this oracle. */
static const char readable_document[] =
    "\357\273\277-- exact preamble\r\n"
    "\r\n"
    "\\page(p1,width:8in,height:10in){\r\n"
    "  \\frame(f1,x:1in,y:1in,width:3in,height:8in)\r\n"
    "  \\frame(f2,x:4in,y:1in,width:3in,height:8in)\r\n"
    "}\r\n"
    "\r\n"
    "\\story(lede,through:[f1,f2]){\\block(composer:line){A \\strong{story}.}}\r\n"
    "\r\n"
    "\\story(unplaced,through:[]){}\r\n"
    "\r\n"
    "\r\n"
    "\r\n"
    "\r\n";

static bool page_ids(const char *, const char *);

static bool readable_declarations(void)
{
    fixture old = {0};
    fixture readable = {0};
    CHECK(prepare(&old, document));
    CHECK(prepare(&readable, readable_document));
    litryn_publishing_report a = {0};
    litryn_publishing_report b = {0};
    CHECK(built(litryn_publishing_build_libraries(litryn_allocator_system(), old.source,
                                                  (litryn_source_id){91}, old.authored, NULL, NULL,
                                                  &a),
                &a) == LITRYN_OK);
    CHECK(built(litryn_publishing_build_libraries(litryn_allocator_system(), readable.source,
                                                  (litryn_source_id){91}, readable.authored, NULL,
                                                  NULL, &b),
                &b) == LITRYN_OK);
    if (b.outcome != LITRYN_PUBLISHING_READY)
    {
        fprintf(stderr, "readable outcome %u at %zu\n", (unsigned)b.outcome, b.origin.start);
    }
    CHECK(a.outcome == LITRYN_PUBLISHING_READY && b.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view x;
    litryn_publishing_view y;
    CHECK(litryn_publishing_get(a.result, &x) == LITRYN_OK);
    CHECK(litryn_publishing_get(b.result, &y) == LITRYN_OK);
    CHECK(x.page_count == y.page_count && x.story_count == y.story_count &&
          x.frame_count == y.frame_count);
    CHECK(!strcmp(litryn_publishing_page_at(x.order, 0).id,
                  litryn_publishing_page_at(y.order, 0).id));
    CHECK(litryn_publishing_page_definition_at(x.order, 0)->paper->width.absolute.numerator ==
          litryn_publishing_page_definition_at(y.order, 0)->paper->width.absolute.numerator);
    CHECK(litryn_publishing_page_definition_at(y.order, 0)->paper->bleed[0].absolute.numerator ==
              0 &&
          litryn_publishing_page_definition_at(y.order, 0)->paper->bleed[0].absolute.denominator ==
              1);
    for (size_t i = 0; i < x.story_count; ++i)
    {
        const litryn_publishing_story_view p = litryn_publishing_story_at(x.order, i);
        const litryn_publishing_story_view q = litryn_publishing_story_at(y.order, i);
        CHECK(!strcmp(p.definition->id, q.definition->id) && p.first_frame == q.first_frame);
        CHECK(q.definition->declaration.start < q.definition->whole.start);
    }
    for (size_t i = 0; i < x.frame_count; ++i)
    {
        CHECK(!strcmp(litryn_publishing_frame_at(x.order, i).id,
                      litryn_publishing_frame_at(y.order, i).id));
        CHECK(litryn_publishing_frame_at(x.order, i).page ==
                  litryn_publishing_frame_at(y.order, i).page &&
              litryn_publishing_frame_at(x.order, i).story ==
                  litryn_publishing_frame_at(y.order, i).story &&
              litryn_publishing_frame_at(x.order, i).next ==
                  litryn_publishing_frame_at(y.order, i).next &&
              litryn_publishing_frame_at(x.order, i).paint ==
                  litryn_publishing_frame_at(y.order, i).paint &&
              litryn_publishing_frame_at(x.order, i).definition->columns ==
                  litryn_publishing_frame_at(y.order, i).definition->columns);
        for (size_t j = 0; j < LITRYN_PUBLISHING_FRAME_LENGTHS; ++j)
        {
            CHECK(
                litryn_publishing_frame_at(x.order, i).definition->lengths[j].absolute.numerator ==
                litryn_publishing_frame_at(y.order, i).definition->lengths[j].absolute.numerator);
            CHECK(
                litryn_publishing_frame_at(x.order, i)
                    .definition->lengths[j]
                    .absolute.denominator ==
                litryn_publishing_frame_at(y.order, i).definition->lengths[j].absolute.denominator);
        }
        CHECK(litryn_publishing_frame_at(y.order, i)
                  .definition->origins[LITRYN_PUBLISHING_INSET]
                  .length == 0);
        CHECK(litryn_publishing_frame_at(y.order, i).definition->declaration.start <
              litryn_publishing_frame_at(y.order, i).definition->own_origin.start);
    }
    litryn_publishing_report_destroy(&a);
    litryn_publishing_report_destroy(&b);
    destroy(&old);
    destroy(&readable);
    /* A page body holds objects; prose there is no object (3010). */
    CHECK(outcome("\\page(ordinary){Generic}", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(outcome("\\document(authoring:2)", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(outcome("\n\\page(p,width:8in,height:10in)\n\n"
                  "\\page(p,width:8in,height:10in)",
                  LITRYN_PUBLISHING_DUPLICATE));
    /* Any other root call has no receiver: it refuses without running. */
    CHECK(outcome("\n\\page(p,width:8in,height:10in)\n\n"
                  "\\unknown",
                  LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(outcome("\n"
                  "\\page(p,width:8in,height:10in)\n"
                  "\n"
                  "\\story(s,through:[]){One}{Two}",
                  /* One body; {Two} is root text beside the story, not a second body. */
                  LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(outcome("\n"
                  "\\page(p,width:8in,height:10in){\n"
                  "  \\frame(f,x:1in,y:1in,width:2in,height:3in)\n"
                  "}\n"
                  "\n",
                  LITRYN_PUBLISHING_UNSUPPORTED));
    /* An omitted width is not fitted to the text. */
    CHECK(refused_with_hint("\n"
                            "\\page(p,width:8in,height:10in){\n"
                            "  \\frame(f,x:1in,y:1in,height:3in)\n"
                            "}\n"
                            "\n",
                            LITRYN_PUBLISHING_HINT_FRAME_GROW, "\\frame(f", "width written"));
    puts("PASS readable declarations, explicit and omitted defaults, original origins and "
         "root admission");
    return true;
}

static bool readable_furniture_and_resources(void)
{
    const char *text = "\n"
                       "\\page(p,width:8in,height:10in,decorations:[journal]){\n"
                       "\n"
                       "  \\image(\"images/river.png\",x:1in,y:2in,height:4in)\n"
                       "}\n"
                       "\n"
                       "\\artwork(journal){\n"
                       "\\frame(folio,x:1in,y:9in,width:1in,height:0.5in){Footer}\n"
                       "}\n"
                       "\n"
                       "\\style(body,font-size:12pt)\n"
                       "\n"
                       "\\story(s,through:[]){\\block(body){Text}}";
    CHECK(outcome(text, LITRYN_PUBLISHING_READY));
    fixture f = {0};
    CHECK(prepare(&f, text));
    test_allocator_state state;
    state = (test_allocator_state){0};
    litryn_publishing_report report = {0};
    litryn_result built;
    CHECK(build_files(test_allocator_make(&state), &f, text, NULL, &report, &built) &&
          built == LITRYN_OK);
    const size_t attempts = state.attempts;
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK);
    CHECK(view.resource_count == 1 && view.images[0].digest[0] == 0x68 &&
          view.images[0].specified == LITRYN_PUBLISHING_IMAGE_HEIGHT_SET);
    CHECK(view.furniture_count == 1 && view.instance_count == 1);
    litryn_publishing_report_destroy(&report);
    CHECK(state.live_count == 0);
    for (size_t i = 1; i <= attempts; ++i)
    {
        state = (test_allocator_state){0};
        state.fail_on_attempt = i;
        report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_CYCLE};
        CHECK(build_files(test_allocator_make(&state), &f, text, NULL, &report, &built) &&
              built == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(report.outcome == LITRYN_PUBLISHING_CYCLE && state.live_count == 0);
    }
    destroy(&f);
    puts("PASS readable decoration Content, an image's file and allocation atomicity");
    return true;
}

/* Reparse the actual proposed bytes independently; never test an expanded surrogate. */
static bool readable_apply(fixture *f, const litryn_source_edit *edits, size_t count,
                           const char *present, const char *absent)
{
    CHECK(litryn_source_apply(f->source, 1, edits, count) == LITRYN_OK);
    const size_t n = litryn_source_length(f->source);
    char text[8192];
    CHECK(n < sizeof(text));
    CHECK(litryn_source_copy(f->source, 2, 0, n, text) == LITRYN_OK);
    text[n] = 0;
    if (present && !strstr(text, present))
    {
        fprintf(stderr, "expected [%s] in:\n%s\n", present, text);
    }
    CHECK(!present || strstr(text, present));
    CHECK(!absent || !strstr(text, absent));
    CHECK(outcome(text, LITRYN_PUBLISHING_READY));
    return true;
}

static bool free_frame_names(void)
{
    const char text[] = "\\page(frame1)\n\\paginate(story1){\\heading(frame2){Title}}\n";
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        fixture f = {0};
        CHECK(prepare(&f, text));
        litryn_publishing_report r = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        litryn_publishing_frame_create request = create_request();
        request.page = "frame1";
        request.story = request.after = NULL;
        char bytes[2048] = {'!'};
        litryn_publishing_frame_plan plan = {.count = 99};
        const char *taken[] = {"frame1", "frame2", "story1"};
        for (size_t i = 0; i < sizeof(taken) / sizeof(taken[0]); ++i)
        {
            request.id = taken[i];
            CHECK(litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1,
                                                 &request, bytes, sizeof(bytes), &plan,
                                                 false) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(bytes[0] == '!' && plan.count == 99);
        }
        request.id = mode ? "story2" : NULL;
        CHECK(litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1,
                                             &request, bytes, sizeof(bytes), &plan,
                                             false) == LITRYN_OK);
        CHECK(readable_apply(&f, plan.edits, plan.count,
                             mode ? "\\story(story3, through: story2){}"
                                  : "\\story(story2, through: frame3){}",
                             NULL));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS new frame and story names avoid page, paginate and heading ids and each other");
    return true;
}

static bool long_frame_names(void)
{
    char name[1201];
    memset(name, 't', sizeof(name) - 1);
    name[sizeof(name) - 1] = 0;
    for (unsigned fresh = 0; fresh < 2; ++fresh)
    {
        fixture f = {0};
        CHECK(prepare(&f, readable_document));
        test_allocator_state memory = {0};
        litryn_publishing_report r = {0};
        CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        litryn_publishing_frame_create request = create_request();
        request.id = name;
        if (fresh)
        {
            request.story = request.after = NULL;
        }
        char bytes[4096] = {'!'};
        litryn_publishing_frame_plan plan = {.count = 99};
        const size_t held = memory.live_count;
        for (size_t failure = 1;; ++failure)
        {
            memory.fail_on_attempt = memory.attempts + failure;
            const litryn_result result =
                litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1,
                                               &request, bytes, sizeof(bytes), &plan, true);
            CHECK(memory.live_count == held && !memory.metadata_error);
            if (result == LITRYN_OK)
            {
                CHECK(memory.attempts < memory.fail_on_attempt);
                break;
            }
            CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY && bytes[0] == '!' && plan.count == 99 &&
                  litryn_source_revision(f.source) == 1);
        }
        memory.fail_on_attempt = 0;
        char through[1400];
        snprintf(through, sizeof(through), fresh ? "through:%s){}" : "through:[f1,%s,f2]", name);
        CHECK(readable_apply(&f, plan.edits, plan.count, through, NULL));
        litryn_publishing_report_destroy(&r);
        CHECK(!memory.live_count && !memory.metadata_error);
        destroy(&f);
    }
    puts(
        "PASS frame names kept whole in new and existing story threads through allocation failure");
    return true;
}

static bool readable_creation(void)
{
    for (unsigned format = 0; format < 2; ++format)
        for (unsigned operation = 0; operation < 4; ++operation)
        {
            fixture f = {0};
            CHECK(prepare(&f, readable_document));
            litryn_publishing_report r;
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                    (litryn_source_id){91}, f.authored, NULL, NULL,
                                                    &r) == LITRYN_OK &&
                  r.result);
            litryn_publishing_frame_create request = create_request();
            if (operation != 3)
            {
                request.id = operation == 0 ? NULL : "";
            }
            if (!operation || operation == 3)
            {
                request.story = request.after = "";
            }
            char bytes[2048];
            memset(bytes, '!', sizeof(bytes));
            litryn_publishing_frame_plan plan = {.count = 99};
            for (size_t capacity = 0; capacity < 2; ++capacity)
            {
                const litryn_result status =
                    operation == 2
                        ? litryn_publishing_create_page(r.result, f.source, (litryn_source_id){91},
                                                        1, "p1", bytes, capacity, &plan,
                                                        format != 0)
                        : litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91},
                                                         1, &request, bytes, capacity, &plan,
                                                         format != 0);
                CHECK(status == LITRYN_ERROR_LIMIT && plan.count == 99 && bytes[0] == '!');
                CHECK(litryn_source_revision(f.source) == 1);
            }
            const litryn_result status =
                operation == 2
                    ? litryn_publishing_create_page(r.result, f.source, (litryn_source_id){91}, 1,
                                                    "p1", bytes, sizeof(bytes), &plan, format != 0)
                    : litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1,
                                                     &request, bytes, sizeof(bytes), &plan,
                                                     format != 0);
            CHECK(status == LITRYN_OK);
            CHECK(readable_apply(&f, plan.edits, plan.count,
                                 operation == 2 ? (format ? "\\page(width:8in,height:10in)"
                                                          : "\\page(width: 8in, height: 10in)")
                                 : operation == 3
                                     ? (format ? "\\story(story1,through:new-frame){}"
                                               : "\\story(story1, through: new-frame){}")
                                 : operation == 0 ? (format ? "\\story(story1,through:frame1){}"
                                                            : "\\story(story1, through: frame1){}")
                                                  : "through:[f1,frame1,f2]",
                                 NULL));
            litryn_publishing_report_destroy(&r);
            destroy(&f);
        }
    puts("PASS native automatic frame/story/page creation, capacity refusal leaves bytes and plans "
         "exact");
    return true;
}

/* A new page writes its paper where it is not the document's, and each edge of its bleed where
 * the document gives that edge another, in the unit of the page it is made from: a page on the
 * document's paper and bleed has no options. */
static bool page_creation_restates_nothing(void)
{
    static const struct
    {
        const char *reference, *expected;
    } cases[] = {
        {"plain", "\n\\page"},
        {"narrow", "\n\\page(width:6in)"},
        {"inner", "\n\\page(bleed:(left:0in))"},
        {"wide", "\n\\page(bleed:0.5in)"},
        {"framed", "\n\\page(decorations:[mark])"},
    };

    const char text[] = "\\document(size:letter,bleed:0.25in)\n"
                        "\\artwork(mark){}\n"
                        "\\page(plain)\n"
                        "\\page(narrow,width:6in)\n"
                        "\\page(inner,bleed:(left:0in))\n"
                        "\\page(wide,bleed:0.5in)\n"
                        "\\page(framed,decorations:[mark])\n";
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, text));
        CHECK(build_named_files(&f, text, &r) && r.result);
        char bytes[512];
        litryn_publishing_frame_plan plan = {0};
        CHECK(litryn_publishing_create_page(r.result, f.source, (litryn_source_id){91}, 1,
                                            cases[i].reference, bytes, sizeof(bytes), &plan,
                                            true) == LITRYN_OK &&
              plan.count == 1);
        char added[sizeof(bytes) + 1] = {0};
        memcpy(added, plan.edits[0].insert, plan.edits[0].insert_length);
        if (strcmp(added, cases[i].expected))
        {
            fprintf(stderr, "page from %s wrote [%s], expected [%s]\n", cases[i].reference, added,
                    cases[i].expected);
        }
        CHECK(!strcmp(added, cases[i].expected));
        CHECK(readable_apply(&f, plan.edits, plan.count, NULL, NULL));
        litryn_publishing_destroy(r.result);
        destroy(&f);
    }
    /* Without the document's paper a page takes A4: other paper is named. */
    const char unsized[] = "\\page(p,size:letter)\n\\page(q)\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, unsized));
    CHECK(build_named_files(&f, unsized, &r) && r.result);
    char bytes[512];
    litryn_publishing_frame_plan plan = {0};
    CHECK(litryn_publishing_create_page(r.result, f.source, (litryn_source_id){91}, 1, "p", bytes,
                                        sizeof(bytes), &plan, true) == LITRYN_OK &&
          plan.count == 1 && plan.edits[0].insert_length < sizeof(bytes));
    char added[sizeof(bytes) + 1] = {0};
    memcpy(added, plan.edits[0].insert, plan.edits[0].insert_length);
    CHECK(holds(added, "\\page(width:612pt,height:792pt)"));
    CHECK(litryn_publishing_create_page(r.result, f.source, (litryn_source_id){91}, 1, "q", bytes,
                                        sizeof(bytes), &plan, true) == LITRYN_OK &&
          plan.count == 1 && plan.edits[0].insert_length == 6 &&
          !memcmp(plan.edits[0].insert, "\n\\page", 6));
    litryn_publishing_destroy(r.result);
    destroy(&f);
    puts("PASS a new page restates neither the document's paper nor its bleed");
    return true;
}

/* Extend's frame copies the tail's box, x and y where not zero, and only the inset, gutter,
 * columns and balance the tail writes itself: what its style gives, the copied style gives. */
static bool extend_restates_nothing(void)
{
    const char text[] = "\\style(boxed,inset:6pt)\n"
                        "\\page(p,width:4in,height:4in){\n"
                        "  \\frame(f,x:0in,y:0in,width:2in,height:1in,gutter:0.25in,columns:2,"
                        "column-balance:true,style:boxed)\n"
                        "}\n"
                        "\\story(s,through:[f]){Words.}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_extend_plan plan = {0};
    CHECK(litryn_publishing_extend_thread(litryn_allocator_system(), r.result, f.source,
                                          (litryn_source_id){91}, 1, "f", 1, true,
                                          &plan) == LITRYN_OK);
    char added[1024] = {0};
    size_t used = 0;
    const litryn_source_edit *edits = plan.edits.data;
    for (size_t i = 0; i < plan.edits.length; ++i)
    {
        CHECK(used + edits[i].insert_length + 1 < sizeof(added));
        memcpy(added + used, edits[i].insert, edits[i].insert_length);
        used += edits[i].insert_length;
        added[used++] = '|';
    }
    CHECK(holds(added, "\\page(width:4in,height:4in){\n"
                       "  \\frame(frame1,width:2in,height:1in,gutter:0.25in,columns:2,"
                       "column-balance:true,style:boxed)\n"
                       "}"));
    CHECK(!strstr(added, "inset") && !strstr(added, "x:"));
    CHECK(readable_apply(&f, plan.edits.data, plan.edits.length, NULL, NULL));
    litryn_publishing_extend_plan_destroy(&plan);
    litryn_publishing_destroy(r.result);
    destroy(&f);
    /* Where a `for: \\frame` style may give a frame its own inset, gutter or columns, a new
     * frame writes the ones asked for, the language's defaults too. */
    const char styled[] = "\\style(for:\\frame,inset:6pt)\n"
                          "\\page(p1,width:8in,height:10in){\n"
                          "  \\frame(f1,x:1in,y:1in,width:2in,height:1in)\n"
                          "}\n"
                          "\\story(lede,through:[f1]){Words.}\n";
    CHECK(prepare(&f, styled));
    r = (litryn_publishing_report){0};
    CHECK(build_named_files(&f, styled, &r) && r.result);
    const litryn_publishing_frame_create request = create_request();
    char bytes[1024];
    litryn_publishing_frame_plan created = {0};
    CHECK(litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1, &request,
                                         bytes, sizeof(bytes), &created, true) == LITRYN_OK);
    CHECK(created.count == 2 && created.edits[0].insert_length < sizeof(added));
    memset(added, 0, sizeof(added));
    memcpy(added, created.edits[0].insert, created.edits[0].insert_length);
    CHECK(holds(added, "\\frame(new-frame,width:144pt,height:216pt,inset:0pt,gutter:0pt,"
                       "columns:1)"));
    CHECK(readable_apply(&f, created.edits, created.count, NULL, NULL));
    litryn_publishing_destroy(r.result);
    destroy(&f);
    puts("PASS Extend's frame restates neither zero places nor what its style gives; a new frame "
         "writes what a for: frame style may change");
    return true;
}

static bool readable_mutations(void)
{
    for (unsigned operation = 0; operation < 4; ++operation)
    {
        fixture f = {0};
        CHECK(prepare(&f, readable_document));
        litryn_publishing_report r;
        litryn_publishing_view v;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
        char bytes[2048];
        if (operation == 0)
        {
            litryn_publishing_geometry_plan plan;
            litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS];
            memcpy(values, litryn_publishing_frame_at(v.order, 0).definition->lengths,
                   sizeof(values));
            values[4].absolute = (litryn_quantity_rational){1, 10, false};
            values[5].absolute = (litryn_quantity_rational){1, 20, false};
            CHECK(litryn_publishing_frame_geometry(
                      r.result, f.source, (litryn_source_id){91}, 1, "f1", (1u << 4) | (1u << 5),
                      values, bytes, sizeof(bytes), &plan, LITRYN_FORM_EXACT) == LITRYN_OK);
            CHECK(plan.count == 1 && plan.edits[0].delete_length == 0);
            CHECK(readable_apply(&f, plan.edits, plan.count,
                                 "\\frame(f1,inset:0.1in,gutter:0.05in,x:1in", NULL));
        }
        else if (operation == 1)
        {
            litryn_publishing_thread_plan plan;
            const char *const order[] = {"f2", "f1"};
            CHECK(litryn_publishing_thread(r.result, f.source, (litryn_source_id){91}, 1, "lede",
                                           order, 2, bytes, sizeof(bytes), &plan) == LITRYN_OK);
            CHECK(plan.count == 1);
            CHECK(readable_apply(&f, plan.edits, plan.count, "through:[f2,f1]", NULL));
            litryn_publishing_thread_plan_destroy(&plan);
        }
        else
        {
            litryn_publishing_frame_create request = create_request();
            request.after = "f2";
            litryn_publishing_frame_plan plan;
            if (operation == 2)
            {
                CHECK(litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1,
                                                     &request, bytes, sizeof(bytes), &plan,
                                                     true) == LITRYN_OK);
                CHECK(plan.count == 2);
                CHECK(readable_apply(&f, plan.edits, plan.count, "through:[f1,f2,new-frame]",
                                     "columns:"));
            }
            else
            {
                litryn_publishing_arrange_plan removed;
                CHECK(tree_plan(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, "f2",
                                &removed));
                CHECK(readable_apply(
                    &f, removed.edits.data, removed.edits.length,
                    "\\story(lede,through:f1){\\block(composer:line){A \\strong{story}.}}",
                    "\\frame(f2"));
                litryn_publishing_arrange_plan_destroy(&removed);
            }
        }
        char preamble[24];
        CHECK(litryn_source_copy(f.source, 2, 0, sizeof(preamble), preamble) == LITRYN_OK);
        CHECK(!memcmp(preamble, readable_document, sizeof(preamble)));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    const char source[] =
        "\xef\xbb\xbf-- keep\r\n"
        "\r\n"
        "\\artwork(journal){\\frame(folio,x:1in,y:9in,width:1in,height:0.5in){Footer}}\r\n"
        "\r\n"
        "\\page(p,width:8in,height:10in,decorations:[journal]){\r\n"
        "  \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))\r\n"
        "  "
        "\\image(\"images/photo.png\",x:0in,y:0in,width:1in)\r\n"
        "}\r\n"
        "\r\n"
        "-- keep between\r\n"
        "\\page(q,width:8in,height:10in){}\r\n"
        "\r\n"
        "\r\n"
        "\r\n"
        "\r\n"
        "\r\n";
    CHECK(outcome(source, LITRYN_PUBLISHING_READY));
    for (unsigned operation = 0; operation < 10; ++operation)
    {
        fixture f = {0};
        CHECK(prepare(&f, source));
        litryn_publishing_report r;
        litryn_publishing_view v;
        CHECK(build_named_files(&f, source, &r) && r.result);
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
        char bytes[2048];
        if (operation < 3)
        {
            litryn_publishing_frame_plan plan;
            const char *const twice[] = {"journal", "journal"};
            CHECK(litryn_publishing_owner_decorations(r.result, f.source, (litryn_source_id){91}, 1,
                                                      operation == 1 ? "q" : "p", twice, operation,
                                                      bytes, sizeof(bytes), &plan) == LITRYN_OK);
            CHECK(readable_apply(&f, plan.edits, plan.count,
                                 operation == 0   ? "decorations:[]){"
                                 : operation == 1 ? "height:10in, decorations: journal){}"
                                                  : "decorations:[journal, journal]){",
                                 NULL));
        }
        else if (operation == 3)
        {
            const char *const order[] = {"q", "p"};
            litryn_publishing_page_plan plan;
            CHECK(litryn_publishing_reorder_pages(litryn_allocator_system(), r.result, f.source,
                                                  (litryn_source_id){91}, 1, order, 2,
                                                  &plan) == LITRYN_OK);
            CHECK(readable_apply(&f, plan.edits, plan.count,
                                 "\\page(q,width:8in,height:10in){}\r\n\r\n-- keep "
                                 "between\r\n\\page(p",
                                 NULL));
            litryn_publishing_page_plan_destroy(&plan);
        }
        else if (operation < 7)
        {
            litryn_publishing_graphic request = v.graphics[0];
            request.id = graphic_key(&v, 0);
            request.lengths[0].absolute.numerator = 2;
            if (operation == 6)
            {
                litryn_publishing_arrange_plan removed;
                CHECK(tree_plan(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, request.id,
                                &removed));
                CHECK(readable_apply(&f, removed.edits.data, removed.edits.length, NULL,
                                     "\\rectangle("));
                litryn_publishing_arrange_plan_destroy(&removed);
                litryn_publishing_report_destroy(&r);
                destroy(&f);
                continue;
            }
            if (operation == 5)
            {
                request.id = "";
                memset(request.rgb, 0, sizeof(request.rgb));
            }
            litryn_publishing_graphic_plan plan;
            CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                                 operation == 5 ? LITRYN_PUBLISHING_GRAPHIC_CREATE
                                                                : LITRYN_PUBLISHING_GRAPHIC_UPDATE,
                                                 &request, bytes, sizeof(bytes), &plan, true,
                                                 LITRYN_FORM_EXACT) == LITRYN_OK);
            /* Every geometry field is required, so an update only replaces values: the changed
             * value's bytes alone. A new rectangle is written whole, unpainted. */
            CHECK(operation != 4 || plan.count == 1);
            CHECK(readable_apply(&f, plan.edits, plan.count,
                                 operation == 5
                                     ? "\\rectangle(x:144pt,y:0pt,width:72pt,height:72pt)"
                                     : "\\rectangle(x:2in,y:0in,width:1in,height:1in,"
                                       "fill:(r:1,g:2,b:3))",
                                 operation == 4 ? "\\rectangle(x:0in" : NULL));
        }
        else
        {
            litryn_publishing_image request = v.images[0];
            request.id = image_key(&v, 0);
            memset(request.digest, 0x1a, sizeof(request.digest));
            if (operation == 9)
            {
                litryn_publishing_arrange_plan removed;
                CHECK(tree_plan(r.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, request.id,
                                &removed));
                CHECK(
                    readable_apply(&f, removed.edits.data, removed.edits.length, NULL, "\\image("));
                litryn_publishing_arrange_plan_destroy(&removed);
                litryn_publishing_report_destroy(&r);
                destroy(&f);
                continue;
            }
            if (operation == 8)
            {
                request.id = "";
            }
            litryn_publishing_image_plan plan;
            CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                               operation == 8 ? LITRYN_PUBLISHING_IMAGE_CREATE
                                                              : LITRYN_PUBLISHING_IMAGE_UPDATE,
                                               &request, bytes, sizeof(bytes), &plan, true,
                                               LITRYN_FORM_EXACT) == LITRYN_OK);
            CHECK(!strcmp(plan.acquired, REQUEST_FILE));
            /* Updated, the file is the new bytes' path; created, a second image names it. */
            CHECK(readable_apply(&f, plan.edits, plan.count, "\\image(\"" REQUEST_FILE "\",x:",
                                 operation == 7 ? "images/photo.png" : NULL));
        }
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    /* A line's stroke is black unless written, and a rectangle's may be a paint (LANGUAGE
     * §5); a length alone is no paint. */
    CHECK(outcome("\\page(p,width:8in,height:10in){\\line(x:0in,y:0in,to:(x:1in,y:1in))}\n",
                  LITRYN_PUBLISHING_READY));
    CHECK(outcome("\\page(p,width:8in,height:10in){\\rectangle(x:0in,y:0in,"
                  "width:1in,height:1in,fill:(r:1,g:2,b:3),stroke:(r:4,g:5,b:6))}\n",
                  LITRYN_PUBLISHING_READY));
    CHECK(outcome("\\page(p,width:8in,height:10in){\\rectangle(x:0in,y:0in,"
                  "width:1in,height:1in,fill:(r:1,g:2,b:3),stroke:1pt)}\n",
                  LITRYN_PUBLISHING_UNSUPPORTED));
    puts("PASS readable minimal edits, omitted defaults, thread/create/delete, page bodies, media "
         "resources and cold reparsing");
    return true;
}

/* Sending a node to the back or front moves its declaration among its siblings. */
static bool sibling_order(void)
{
    fixture f = {0};
    CHECK(prepare(&f, document));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    test_allocator_state memory = {0};
    litryn_publishing_arrange_plan plan;
    CHECK(arrange(test_allocator_make(&memory), graph.result, f.source, 91, 1, "f2", false,
                  &plan) == LITRYN_OK);
    CHECK(plan.edits.length == 2);
    const size_t allocations = memory.attempts;
    litryn_publishing_arrange_plan_destroy(&plan);
    CHECK(!memory.live_count);
    for (size_t i = 1; i <= allocations; ++i)
    {
        memory = (test_allocator_state){.fail_on_attempt = i};
        const litryn_publishing_arrange_plan sentinel = {.edits = {.length = 999}};
        plan = sentinel;
        CHECK(arrange(test_allocator_make(&memory), graph.result, f.source, 91, 1, "f2", false,
                      &plan) != LITRYN_OK);
        CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && !memory.live_count);
        CHECK(litryn_source_revision(f.source) == 1);
    }
    for (unsigned invalid = 0; invalid < 3; ++invalid)
    {
        const litryn_publishing_arrange_plan sentinel = {.edits = {.length = 999}};
        plan = sentinel;
        CHECK(arrange(litryn_allocator_system(), graph.result, f.source, invalid == 0 ? 92 : 91,
                      invalid == 1 ? 2 : 1, invalid == 2 ? "unknown" : "f2", false,
                      &plan) != LITRYN_OK);
        CHECK(!memcmp(&plan, &sentinel, sizeof(plan)));
    }
    CHECK(arrange(litryn_allocator_system(), graph.result, f.source, 91, 1, "f2", true, &plan) ==
          LITRYN_OK);
    CHECK(!plan.edits.length);
    litryn_publishing_arrange_plan_destroy(&plan);
    CHECK(arrange(litryn_allocator_system(), graph.result, f.source, 91, 1, "f2", false, &plan) ==
          LITRYN_OK);
    CHECK(readable_apply(&f, plan.edits.data, plan.edits.length, NULL, NULL));
    /* Each frame's line changes place; every other byte, BOM and CRLF included, is exact. */
    char expected[sizeof(document)], actual[sizeof(document)];
    const char *const first_line = strstr(document, "\\frame(f1");
    const char *const second_line = strstr(document, "\\frame(f2");
    const size_t first_length = (size_t)(strstr(first_line, "\r\n") - first_line);
    const size_t second_length = (size_t)(strstr(second_line, "\r\n") - second_line);
    size_t used = (size_t)(first_line - document);
    memcpy(expected, document, used);
    memcpy(expected + used, second_line, second_length);
    used += second_length;
    memcpy(expected + used, first_line + first_length,
           (size_t)(second_line - first_line) - first_length);
    used += (size_t)(second_line - first_line) - first_length;
    memcpy(expected + used, first_line, first_length);
    used += first_length;
    strcpy(expected + used, second_line + second_length);
    CHECK(litryn_source_copy(f.source, 2, 0, sizeof(document) - 1, actual) == LITRYN_OK);
    CHECK(!memcmp(actual, expected, sizeof(document) - 1));
    litryn_publishing_arrange_plan_destroy(&plan);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS sibling order: exact declaration moves, preserved trivia, cold parse, no-op and "
         "allocation atomicity");
    return true;
}

static bool page_ids(const char *text, const char *expected)
{
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(
        built(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL, &r),
              &r) == LITRYN_OK);
    if (!r.result)
    {
        fprintf(stderr, "graph refused %u at %zu: %s\n", (unsigned)r.outcome, r.origin.start, text);
    }
    CHECK(r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    char actual[512] = {0};
    for (size_t i = 0; i < v.page_count; ++i)
    {
        strcat(actual, i ? " " : "");
        strcat(actual, litryn_publishing_page_at(v.order, i).id);
    }
    if (strcmp(actual, expected))
    {
        fprintf(stderr, "pages \"%s\" expected \"%s\": %s\n", actual, expected, text);
    }
    CHECK(same(actual, expected));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

/* A removed spelling is refused at its own bytes with a current-language hint. */
static bool refused_with_hint(const char *text, litryn_publishing_hint hint, const char *spelled,
                              const char *message)
{
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(
        built(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL, &r),
              &r) == LITRYN_OK);
    graph_first_problem(&r);
    if (r.result || r.outcome != LITRYN_PUBLISHING_UNSUPPORTED || r.hint != hint)
    {
        fprintf(stderr, "outcome %u hint %u expected hint %u: %s\n", (unsigned)r.outcome,
                (unsigned)r.hint, (unsigned)hint, text);
    }
    CHECK(!r.result && r.outcome == LITRYN_PUBLISHING_UNSUPPORTED && r.hint == hint);
    if (strlen(spelled) > r.origin.length ||
        memcmp(text + r.origin.start, spelled, strlen(spelled)))
    {
        fprintf(stderr, "refused at \"%.*s\", expected \"%s\"\n", (int)r.origin.length,
                text + r.origin.start, spelled);
    }
    CHECK(strlen(spelled) <= r.origin.length &&
          !memcmp(text + r.origin.start, spelled, strlen(spelled)));
    if (!strstr(litryn_publishing_hint_message(hint), message))
    {
        fprintf(stderr, "hint \"%s\" lacks \"%s\"\n", litryn_publishing_hint_message(hint),
                message);
    }
    CHECK(strstr(litryn_publishing_hint_message(hint), message));
    destroy(&f);
    return true;
}

/* Every refusal names its problem's code (protocol/problems.txt) at the bytes it judges, never
 * an unlocated or uncoded refusal: each cause below, written in source, is reported with its
 * code at the first occurrence of `at`. */
static bool refusals_name_their_problem(void)
{
#define TWO_FRAMES \
    "\\page(p, width: 3in, height: 2in){\\frame(f1, x: 0in, y: 0in, width: 1in, height: 1in)" \
    "\\frame(f2, x: 2in, y: 0in, width: 1in, height: 1in)}\n"

    static const struct
    {
        const char *text, *at;
        litryn_publishing_hint hint;
    } cases[] = {
        {"\\style(a, base: b, italic: true)\n\\style(b, base: a, font-weight: 700)\n"
         "\\paginate(s){x}\n",
         "a, font-weight", LITRYN_PUBLISHING_HINT_STYLE_CYCLE},
        {"\\document(reading-order: [s, s])\n\\paginate(s){x}\n", "s]",
         LITRYN_PUBLISHING_HINT_ORDER_TWICE},
        {"\\document(reading-order: [nowhere])\n\\paginate(s){x}\n", "nowhere]",
         LITRYN_PUBLISHING_HINT_STORY_UNKNOWN},
        {"\\style(a.b, italic: true)\n\\paginate(s){x}\n", "a.b", LITRYN_PUBLISHING_HINT_NAME_FORM},
        {"\\document(hyphenate-exceptions: [\"ta-ble\"], hyphenate-exceptions: [\"ca-ble\"])\n"
         "\\paginate(s){x}\n",
         "hyphenate-exceptions", LITRYN_PUBLISHING_HINT_OPTION_TWICE},
        {"\\artwork(loop){\\loop}\n\\page(p, width: 2in, height: 2in){\\loop}\n", "(loop)",
         LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE},
        {"\\page(p, width: 2in, height: 2in){\\image(\"images/a.png\", sha256: \"abc\", x: 0in, "
         "y: 0in)}\n",
         "\"abc\"", LITRYN_PUBLISHING_HINT_PIN_FORM},
        {"\\page(p, width: 2in, height: 2in){\\group(clip: nowhere){\\rectangle(width: 1in, "
         "height: 1in, fill: black)}}\n",
         "nowhere", LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN},
        {"\\paginate(s, text-style: nowhere){x}\n", "nowhere",
         LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN},
        {"\\story(s, through: [nowhere]){x}\n", "nowhere]", LITRYN_PUBLISHING_HINT_FRAME_UNKNOWN},
        {TWO_FRAMES "\\story(s, through: [f1, nowhere]){x}\n", "nowhere]",
         LITRYN_PUBLISHING_HINT_FRAME_UNKNOWN},
        {TWO_FRAMES "\\story(s, through: [f1, f2, f1]){x}\n", "f1]",
         LITRYN_PUBLISHING_HINT_FRAME_THREAD},
        {"\\artwork(a, body: 1in){\\rectangle(width: 1in, height: 1in, fill: black)}\n"
         "\\paginate(s){x}\n",
         "body:", LITRYN_PUBLISHING_HINT_BODY_OPTION},
        /* The later paginate keeps its text and loses the id. */
        {"\\paginate(s){x}\n\\paginate(s){y}\n", "s){y", LITRYN_PUBLISHING_HINT_ELEMENT_ID},
        /* A numbering format's fault is located at its own bytes (LANGUAGE §8): a placeholder
         * its elements do not take, an unclosed brace, a lone `}`, and on a page anything but
         * text before one `{n}`; `{{` and `}}` are braces, an escape is its spelling. */
        {"\\style(for: \\heading, numbering: \"{{x}} {1}.{p}\")\n", "{p}",
         LITRYN_PUBLISHING_HINT_NUMBERING_FORMAT},
        {"\\style(for: \\figure, numbering: \"Fig. {n\")\n", "{n\"",
         LITRYN_PUBLISHING_HINT_NUMBERING_FORMAT},
        {"\\style(for: \\list, numbering: \"{p}{n}} \")\n", "} \"",
         LITRYN_PUBLISHING_HINT_LIST_FORMAT},
        {"\\style(for: \\heading, numbering: \"\\u{7B}x}\")\n", "\\u{7B}x}",
         LITRYN_PUBLISHING_HINT_NUMBERING_FORMAT},
        {"\\paginate(numbering: \"A{{1}}-{n}{tab}\"){x}\n", "{tab}",
         LITRYN_PUBLISHING_HINT_PAGE_FORMAT},
        {"\\paginate(numbering: \"A-{1}\"){x}\n", "{1}", LITRYN_PUBLISHING_HINT_PAGE_FORMAT},
    };

    bool passed = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f = {0};
        CHECK(prepare(&f, cases[i].text));
        litryn_publishing_report r = {0};
        litryn_result status;
        CHECK(build_files(litryn_allocator_system(), &f, cases[i].text, NULL, &r, &status));
        const size_t at = (size_t)(strstr(cases[i].text, cases[i].at) - cases[i].text);
        const bool named = !r.result && r.hint == cases[i].hint && r.origin.length &&
                           r.origin.start == at && !r.origin.source_entry;
        if (!named)
        {
            fprintf(stderr,
                    "case %zu: status %d outcome %u hint %u at %zu+%zu, expected %u at %zu\n", i,
                    (int)status, (unsigned)r.outcome, (unsigned)r.hint, r.origin.start,
                    r.origin.length, (unsigned)cases[i].hint, at);
            passed = false;
        }
        litryn_publishing_destroy(r.result);
        destroy(&f);
    }
#undef TWO_FRAMES
    CHECK(passed);
    puts("refusals name their problem: cycles, unknown ids, names, pins and options twice, each "
         "coded at its bytes; passed");
    return true;
}

/* An id read whole from a build failing at allocation `failure` (0: none): its heading and the
 * `\\ref` naming it, both by the whole id; or the build failed as the allocation did, with nothing
 * left held. `done` when the build made fewer allocations than `failure`. */
static bool heading_id_whole(const fixture *f, const char *id, size_t failure, bool *done)
{
    test_allocator_state memory = {.fail_on_attempt = failure};
    litryn_publishing_report r = {0};
    const litryn_result built =
        litryn_publishing_build_libraries(test_allocator_make(&memory), f->source,
                                          (litryn_source_id){91}, f->authored, NULL, NULL, &r);
    if (built == LITRYN_OK && r.outcome == LITRYN_PUBLISHING_READY)
    {
        const litryn_semantic_index *x = litryn_publishing_semantics(r.result);
        const litryn_semantic_entry *heading = litryn_semantic_find_label(x, id);
        litryn_semantic_records_cursor references = {0};
        const litryn_semantic_reference *ref = litryn_semantic_next_reference(x, &references);
        CHECK(heading && !strcmp(heading->label, id) && ref && !strcmp(ref->label, id) &&
              !litryn_semantic_next_reference(x, &references));
    }
    else
    {
        CHECK(failure && built == LITRYN_ERROR_OUT_OF_MEMORY && !r.result);
    }
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    *done = memory.attempts < failure;
    return true;
}

/* The semantic index's names and text (LANGUAGE §12 "Limits"): an id of 1, 63, 64, 65, 300 and
 * 5000 bytes is held whole and a `\\ref` to it finds it, through every allocation failure of the
 * build at 5000; a title and a label are held whole however long, and every figure kind counts
 * apart, however many there are. */
static bool semantic_bounds(void)
{
    char text[2048];
    static const size_t lengths[] = {1, 63, 64, 65, 300, 5000};
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        const size_t n = lengths[k];
        char *id = malloc(n + 1);
        char *source = malloc(2 * n + 64);
        CHECK(id && source);
        memset(id, 'a', n);
        id[n] = 0;
        const int written =
            snprintf(source, 2 * n + 64, "\\paginate{\\heading(%s){A}\n\nSee \\ref(%s).}", id, id);
        CHECK(written > 0 && (size_t)written < 2 * n + 64);
        fixture f = {0};
        CHECK(prepare(&f, source));
        bool done = false;
        CHECK(heading_id_whole(&f, id, 0, &done));
        for (size_t failure = 1; n == 5000 && !done; ++failure)
        {
            CHECK(heading_id_whole(&f, id, failure, &done));
        }
        destroy(&f);
        free(id);
        free(source);
    }
    /* A 105-byte label, 99999 in capital roman numerals, is held whole, its number all of it,
     * through every allocation failure of the build. */
    char roman[128];
    memset(roman, 'M', 99);
    memcpy(roman + 99, "CMXCIX", 7);
    fixture numbered = {0};
    CHECK(prepare(&numbered, "\\paginate{\\figure(g, numbering: \"{n:I}\", start: 99999){"
                             "\\rectangle(width: 1in, height: 1in, fill: black)}}"));
    for (size_t failure = 1;; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report r = {0};
        const litryn_result built = litryn_publishing_build_libraries(
            test_allocator_make(&memory), numbered.source, (litryn_source_id){91},
            numbered.authored, NULL, NULL, &r);
        if (built == LITRYN_OK && r.outcome == LITRYN_PUBLISHING_READY)
        {
            const litryn_semantic_index *x = litryn_publishing_semantics(r.result);
            const litryn_semantic_entry *figure = litryn_semantic_find_label(x, "g");
            litryn_semantic_span number;
            CHECK(figure && !strcmp(label_numbered(x, figure, &number), roman) &&
                  number.start == 0 && number.end == strlen(roman));
        }
        else
        {
            CHECK(built == LITRYN_ERROR_OUT_OF_MEMORY);
        }
        litryn_publishing_report_destroy(&r);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (memory.attempts < failure)
        {
            CHECK(built == LITRYN_OK);
            break;
        }
    }
    destroy(&numbered);
    /* A counter starts anywhere it can count from (LANGUAGE "Limits"): a heading at 100000, a
     * figure at 4294967295, the next figure there too, since a counter numbers nothing past its
     * width (the value matrix refuses a start past it). */
    fixture wide = {0};
    CHECK(prepare(&wide, "\\paginate{\\heading(h, numbering: arabic, start: 100000){Far}\n\n"
                         "\\figure(f1, start: 4294967295){\\rectangle(width: 1in, height: 1in)}\n\n"
                         "\\figure(f2){\\rectangle(width: 1in, height: 1in)}}"));
    litryn_publishing_report counted = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), wide.source,
                                            (litryn_source_id){91}, wide.authored, NULL, NULL,
                                            &counted) == LITRYN_OK &&
          counted.outcome == LITRYN_PUBLISHING_READY);
    const litryn_semantic_index *semantics = litryn_publishing_semantics(counted.result);
    const litryn_semantic_entry *far = litryn_semantic_find_label(semantics, "h");
    const litryn_semantic_entry *f1 = litryn_semantic_find_label(semantics, "f1");
    const litryn_semantic_entry *f2 = litryn_semantic_find_label(semantics, "f2");
    CHECK(far && !strcmp(label_of(semantics, far), "100000") && f1 &&
          !strcmp(label_of(semantics, f1), "Figure 4294967295") && f2 &&
          !strcmp(label_of(semantics, f2), "Figure 4294967295"));
    litryn_publishing_report_destroy(&counted);
    destroy(&wide);
    /* A 2000-byte title is held whole, which its contents entry reads, through every allocation
     * failure of the build. */
    char *whole = malloc(2048), *title = malloc(2001);
    CHECK(whole && title);
    for (size_t i = 0; i < 2000; ++i)
    {
        title[i] = i % 7 == 6 ? ' ' : (char)('a' + i % 26);
    }
    title[1999] = 'z';
    title[2000] = 0;
    snprintf(whole, 2048, "\\paginate{\\contents\n\n\\heading(h){%s}}", title);
    fixture held = {0};
    CHECK(prepare(&held, whole));
    for (size_t failure = 1;; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report r = {0};
        const litryn_result built = litryn_publishing_build_libraries(
            test_allocator_make(&memory), held.source, (litryn_source_id){91}, held.authored, NULL,
            NULL, &r);
        if (built == LITRYN_OK && r.outcome == LITRYN_PUBLISHING_READY)
        {
            litryn_publishing_view v;
            const litryn_semantic_entry *heading =
                litryn_semantic_find_label(litryn_publishing_semantics(r.result), "h");
            CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && !v.warning_count && heading &&
                  !strcmp(heading->title, title));
        }
        else
        {
            CHECK(built == LITRYN_ERROR_OUT_OF_MEMORY);
        }
        litryn_publishing_report_destroy(&r);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (memory.attempts < failure)
        {
            CHECK(built == LITRYN_OK);
            break;
        }
    }
    destroy(&held);
    free(whole);
    free(title);
    size_t at = (size_t)snprintf(text, sizeof(text), "\\paginate{");
    for (unsigned k = 0; k < 20; ++k)
    {
        at += (size_t)snprintf(text + at, sizeof(text) - at,
                               "\\figure(f%u, kind: k%u){\\rectangle(width: 1in, height: 1in, "
                               "fill: black)}\n\n",
                               k, k);
    }
    snprintf(text + at, sizeof(text) - at, "}");
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    const litryn_semantic_index *x = litryn_publishing_semantics(r.result);
    const litryn_semantic_entry *last = litryn_semantic_find_label(x, "f19");
    CHECK(last && !strcmp(label_of(x, last), "K19 1"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

/* Auto-size (`grow`, LANGUAGE §5): an omitted height on a
 * rectangular frame holding its own text, or its route's last, is derived. Built with no measured
 * area it is a provisional box no wrap reaches and no warning reads; with one, its text area is
 * exactly that many layout units from its fixed edge: below `y` and its inset, or with `grow: up`
 * above `y` less its inset, y then its top. What it does not take is refused at the option. */
static bool grown_frames(void)
{
    static const char text[] = "\\page(p,width:6in,height:8in){\n"
                               "\\frame(a,x:1in,y:1in,width:2in,inset:1in/8){A}\n"
                               "\\frame(b,x:1in,y:7in,width:2in,inset:1in/16,grow:up)\n"
                               "\\frame(c,x:4in,y:1in,width:1in,height:1in)\n"
                               "}\n\\story(s,through:[c,b]){B}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.grown_count == 2);
    CHECK(litryn_publishing_frame_at(v.order, 0).definition->grow == LITRYN_PUBLISHING_GROW_DOWN &&
          litryn_publishing_frame_at(v.order, 0).definition->grown == 0 &&
          !litryn_publishing_frame_at(v.order, 0).definition->grow_measured &&
          litryn_publishing_frame_at(v.order, 1).definition->grow == LITRYN_PUBLISHING_GROW_UP &&
          litryn_publishing_frame_at(v.order, 1).definition->grown == 1 &&
          !litryn_publishing_frame_at(v.order, 2).definition->grow &&
          litryn_publishing_frame_at(v.order, 1).definition->grow_binding.length);
    /* Both provisional text areas extend 64in from the fixed inner edge. The second
     * begins above the page, with its inset above that. */
    CHECK(litryn_publishing_frame_at(v.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_HEIGHT]
                  .absolute.numerator == 257 &&
          litryn_publishing_frame_at(v.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_HEIGHT]
                  .absolute.denominator == 4);
    const litryn_quantity_length *up = litryn_publishing_frame_at(v.order, 1).definition->lengths;
    CHECK(up[LITRYN_PUBLISHING_Y].absolute.negative &&
          up[LITRYN_PUBLISHING_Y].absolute.numerator == 457 &&
          up[LITRYN_PUBLISHING_Y].absolute.denominator == 8 &&
          up[LITRYN_PUBLISHING_HEIGHT].absolute.numerator == 513 &&
          up[LITRYN_PUBLISHING_HEIGHT].absolute.denominator == 8);
    litryn_publishing_report_destroy(&r);
    /* Measured: a's text area 1.5in (3 * 2^31 units), b's 0.25in. */
    const int64_t grown[] = {INT64_C(3) << 31, INT64_C(1) << 30};
    const litryn_publishing_occurrences at = {.grown = grown, .grown_count = 2};
    r = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, &at, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK &&
          litryn_publishing_frame_at(v.order, 0).definition->grow_measured &&
          litryn_publishing_frame_at(v.order, 1).definition->grow_measured);
    /* a: 1.5in + 2 * 1/8in; b: its bottom at 7in, its top 7in less 0.25in less 2 * 1/16in. */
    CHECK(litryn_publishing_frame_at(v.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_HEIGHT]
                  .absolute.numerator == 7 &&
          litryn_publishing_frame_at(v.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_HEIGHT]
                  .absolute.denominator == 4);
    CHECK(litryn_publishing_frame_at(v.order, 1)
                  .definition->lengths[LITRYN_PUBLISHING_Y]
                  .absolute.numerator == 53 &&
          litryn_publishing_frame_at(v.order, 1)
                  .definition->lengths[LITRYN_PUBLISHING_Y]
                  .absolute.denominator == 8 &&
          litryn_publishing_frame_at(v.order, 1)
                  .definition->lengths[LITRYN_PUBLISHING_HEIGHT]
                  .absolute.numerator == 3 &&
          litryn_publishing_frame_at(v.order, 1)
                  .definition->lengths[LITRYN_PUBLISHING_HEIGHT]
                  .absolute.denominator == 8);
    CHECK(v.warning_count == 0);
    litryn_publishing_report_destroy(&r);
    /* Grown past the page and its bleed: warning 4006 at the frame, not 4003. */
    const int64_t tall[] = {INT64_C(8) << 32, INT64_C(1) << 30};
    const litryn_publishing_occurrences past = {.grown = tall, .grown_count = 2};
    r = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, &past, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.warning_count == 1 &&
          v.warnings[0].kind == LITRYN_PUBLISHING_WARNING_FRAME_GROWN &&
          !memcmp(text + v.warnings[0].origin.start, "(a,", 3));
    CHECK(strstr(litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_FRAME_GROWN),
                 "grows with its text past"));
    litryn_publishing_report_destroy(&r);
    /* Even a bad provisional extent must have a representable magnitude. */
    const int64_t invalid[] = {1, INT64_MIN};
    const litryn_publishing_occurrences huge = {.grown = invalid, .grown_count = 2};
    r = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, &huge, NULL,
                                            &r) == LITRYN_ERROR_LIMIT &&
          !r.result);
    destroy(&f);
    /* Refused at the option: another word; with area, shape or along; with both sizes written;
     * with columns or balancing; an omitted height on a frame its route passes on from; and in
     * an artwork. */
    static const char *const refused[][2] = {
        {"\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,width:2in,grow:left){A}}\n", "left"},
        {"\\page(p,width:4in,height:4in){\\frame(a,area:margins,grow:up){A}}\n", "grow:up"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,shape:\\ellipse(width:1in,"
         "height:1in),grow:down){A}}\n",
         "grow:down"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,width:2in,height:1in,grow:up){A}}"
         "\n",
         "grow:up"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,width:2in,columns:2){A}}\n",
         "columns:2"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,width:2in,column-balance:true){A}}"
         "\n",
         "column-balance"},
        {"\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,width:2in)\n"
         "\\frame(b,x:1in,y:3in,width:2in)}\n\\story(s,through:[a,b]){A}\n",
         "(a,"},
        /* In an artwork, composed afresh for each use: neither grows. */
        {"\\artwork(tag){\\frame(a,x:0in,y:0in,width:1in){Tag}}\n"
         "\\page(p,width:4in,height:4in){\\tag(x:1in,y:1in)}\n",
         "\\frame(a"},
        {"\\artwork(tag){\\frame(a,x:0in,y:0in,width:1in,height:1in,grow:down){Tag}}\n"
         "\\paginate(t,width:4in,height:4in,decorations:[tag]){A}\n",
         "grow:down"},
    };
    for (size_t k = 0; k < sizeof(refused) / sizeof(refused[0]); ++k)
    {
        CHECK(refused_with_hint(refused[k][0], LITRYN_PUBLISHING_HINT_FRAME_GROW, refused[k][1],
                                "omitted height fits"));
    }
    /* Along a path, at the option too. */
    CHECK(refused_with_hint("\\page(p,width:4in,height:4in){\\frame(a,x:1in,y:1in,along:\\line("
                            "x:0in,y:0in,to:(x:1in,y:0in)),grow:up){A}}\n",
                            LITRYN_PUBLISHING_HINT_FRAME_GROW, "grow:up", "omitted height fits"));
    puts("PASS grown frames: an omitted height derived from its measured text area, down and up, "
         "provisional until measured; grown past the bleed warns; grow refused where it cannot "
         "apply");
    return true;
}

static bool language_admission(void)
{
    /* An empty source is a ready publication with no story, page or frame. */
    CHECK(page_ids("", ""));
    /* The root has declarations only: text, Content and calls refuse at their own bytes. */
    CHECK(refused_with_hint("Plain prose with \\strong{weight}.\n",
                            LITRYN_PUBLISHING_HINT_ROOT_TEXT, "Plain prose",
                            "text at the document root"));
    CHECK(refused_with_hint("\\style(basic,font-size:12pt)\n\\document(style:basic)\nProse.\n",
                            LITRYN_PUBLISHING_HINT_ROOT_TEXT, "Prose.",
                            "text at the document root"));
    CHECK(refused_with_hint("\\page(cover,width:6in,height:9in)\nBody text.\n",
                            LITRYN_PUBLISHING_HINT_ROOT_TEXT, "Body text.",
                            "text at the document root"));
    CHECK(refused_with_hint("{Grouped}\n", LITRYN_PUBLISHING_HINT_ROOT_CONTENT, "{Grouped}",
                            "a Content group"));
    CHECK(refused_with_hint("\\strong{Weight}\n", LITRYN_PUBLISHING_HINT_COMMAND_PLACE, "\\strong",
                            "cannot stand here"));
    CHECK(refused_with_hint("\\weigh{Weight}\n", LITRYN_PUBLISHING_HINT_ROOT_CALL, "\\weigh",
                            "does nothing at the top level"));
    CHECK(refused_with_hint("\\lua{return}\n\\lua{return}\n", LITRYN_PUBLISHING_HINT_ROOT_SETUP,
                            "\\lua", "at most one root"));
    /* Explicit publications have exactly the declared pages. */
    CHECK(page_ids("\\page(p,width:2in,height:2in)\n", "p"));
    CHECK(page_ids("\\page(p,width:2in,height:2in){\n"
                   "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                   "}\n"
                   "\\story(s,through:[f]){A}\n"
                   "\n",
                   "p"));
    /* A story alone places nothing. */
    CHECK(page_ids("\\story(s,through:[]){A}\n", ""));
    CHECK(page_ids("\\page(cover,width:6in,height:9in)\n"
                   "\\story(s,through:[]){Body text.}\n",
                   "cover"));
    /* main is an ordinary identifier with no flow or page of its own. */
    CHECK(page_ids("\\story(main,through:[]){A}\n", ""));
    CHECK(page_ids("\\page(cover,width:6in,height:9in)\n"
                   "\\paginate(main){Body text.}\n",
                   "cover @main/1"));
    CHECK(page_ids("\\paginate(main){A}\n", "@main/1"));
    /* Default id is the story's; page order is declaration order. */
    CHECK(page_ids("\\page(cover,width:6in,height:9in)\n"
                   "\\paginate(body,margin:(top:1in,bottom:1in)){Guide prose.}\n"
                   "\\page(back,width:6in,height:9in)\n",
                   "cover @body/1 back"));
    CHECK(page_ids("\\paginate(s){A}\n", "@s/1"));
    /* An empty story's flow still derives its initial page; a frame keeps its own page. */
    CHECK(page_ids("\\paginate(s){}\n", "@s/1"));
    CHECK(page_ids("\\page(p,width:3in,height:3in){\n"
                   "  \\frame(f,x:0in,y:0in,width:3in,height:3in)\n"
                   "}\n"
                   "\\story(s,through:[f]){}\n"
                   "\n",
                   "p"));
    /* Each frame has one text owner (LANGUAGE §4): listed by no story, or by two, it is
     * refused where it is named; a story names its frames. */
    CHECK(refused_with_hint("\\page(p,width:2in,height:2in){\n"
                            "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                            "}\n"
                            "\\paginate(s){A}\n",
                            LITRYN_PUBLISHING_HINT_FRAME_OWNER, "(f,", "text from one place"));
    CHECK(refused_with_hint("\\page(p,width:2in,height:2in){\n"
                            "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                            "}\n"
                            "\\story(a,through:[f]){A}\n\\story(b,through:[f]){B}\n",
                            LITRYN_PUBLISHING_HINT_FRAME_THREAD, "f", "listed once"));
    CHECK(refused_with_hint("\\story(a){A}\n", LITRYN_PUBLISHING_HINT_STORY_THROUGH, "(a)",
                            "through:"));
    /* A page written in a paginate's text is among its pages; unsized, after the last. */
    CHECK(page_ids("\\page(p,width:2in,height:2in){\n"
                   "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                   "}\n"
                   "\\story(s,through:[f]){A}\n"
                   "\n"
                   "\\paginate(t,width:2in,height:2in,margin:0in){B\n"
                   "\n"
                   "\\page(w){\n"
                   "  \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:0,g:0,b:0))\n"
                   "}\n"
                   "\n"
                   "C}\n",
                   "p @t/1 w"));
    /* A field a declaration does not have is located at its own bytes. */
    CHECK(refused_with_hint("\\page(p,width:2in,height:2in){\n"
                            "  \\frame(f,nonsense:p,x:0in,y:0in,width:1in,height:1in)\n"
                            "}\n"
                            "\\story(s,through:[f]){}\n",
                            LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "nonsense:p", "no option"));
    CHECK(refused_with_hint("\\story(s,through:[],nonsense:t){A}\n",
                            LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "nonsense:t", "no option"));
    CHECK(refused_with_hint("\\document(nonsense:t)\n", LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                            "nonsense:t", "no option"));
    /* A paginate has a text and may have an id (LANGUAGE §3), unique among stories. */
    CHECK(outcome("\\paginate(width:2in){A}\n", LITRYN_PUBLISHING_READY));
    CHECK(outcome("\\paginate{A}\n", LITRYN_PUBLISHING_READY));
    CHECK(outcome("\\paginate\n", LITRYN_PUBLISHING_STRUCTURE));
    CHECK(outcome("\\paginate(a)\n", LITRYN_PUBLISHING_STRUCTURE));
    CHECK(outcome("\\story(a,through:[]){A}\n"
                  "\\paginate(a){B}\n",
                  LITRYN_PUBLISHING_DUPLICATE));
    CHECK(outcome("\\paginate(x){A}\n"
                  "\\paginate(x){B}\n",
                  LITRYN_PUBLISHING_DUPLICATE));
    CHECK(outcome("\\page(t,width:2in,height:2in)\n"
                  "\\paginate(t){A}\n",
                  LITRYN_PUBLISHING_DUPLICATE));
    /* A frame on a page written in a paginate's text is threaded by a story, like any frame. */
    CHECK(outcome("\\paginate(a){A\n"
                  "\n"
                  "\\page(w){\n"
                  "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                  "}\n"
                  "}\n",
                  LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(page_ids("\\paginate(t){A\n"
                   "\n"
                   "\\page(w){\n"
                   "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                   "}\n"
                   "}\n"
                   "\\story(b,through:[f]){B}\n",
                   "@t/1 w"));
    /* A route names each frame once: a frame listed twice has two places in one thread. */
    CHECK(outcome("\\page(p,width:3in,height:3in){\n"
                  "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n"
                  "  \\frame(g,x:0in,y:1in,width:1in,height:1in)\n"
                  "}\n"
                  "\\story(a,through:[f,g,f]){A}\n",
                  LITRYN_PUBLISHING_UNSUPPORTED));
    /* Geometry: explicit fields validate against the defaults of the omitted ones. */
    CHECK(outcome("\\paginate(s,width:1in,margin:0.75in){A}\n", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\\paginate(s,width:2in,height:2in,margin:(left:1in,right:1in)){A}\n",
                  LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\\paginate(s,columns:100000){A}\n", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\\paginate(s,columns:4294967295){A}\n", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\\paginate(s,margin:(top:-1in)){A}\n", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\\paginate(s,margin:(left:1em)){A}\n", LITRYN_PUBLISHING_GEOMETRY));
    CHECK(outcome("\\artwork(band){\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                  "fill:(r:0,g:0,b:0))}\n"
                  "\\paginate(t,decorations:[band]){}\n",
                  LITRYN_PUBLISHING_READY));
    /* No command pins objects on a generated page: \\occurrence is an unknown name. */
    CHECK(outcome("\\paginate(t){}\n"
                  "\\occurrence(paginate:t,number:1){}\n",
                  LITRYN_PUBLISHING_UNSUPPORTED));
    /* A page inside a paragraph of a paginate's text is one of its pages, and the paragraph goes
     * on after it; so is a page inside a \\block there (LANGUAGE §4 rule 3, §13). */
    CHECK(page_ids("\\paginate(s){Text \\page(p,width:2in,height:2in) inline.}\n", "@s/1 p"));
    CHECK(page_ids("\\style(b,font-size:10pt)\n"
                   "\\paginate(s){A.\n\n\\block(b){B.\n\n\\page(q){}\n\nC.}\n\nD.}\n",
                   "@s/1 q"));
    /* A heading on the line after a page stands alone there, with or without a block around. */
    static const char *const headed[] = {
        "\\paginate(t){A\n\n\\page(w){}\n\\heading(h,level:1){B}}\n",
        "\\paginate(t){A\n\n\\page(w){\n}\n\\heading(h,level:1){B}}\n",
        "\\style(s,font-size:12pt)\n\\paginate(t){\\block(s){A\n\n\\page(w){}\n"
        "\\heading(h,level:1){B}}}\n",
        "\\style(s,font-size:12pt)\n\\paginate(t){\\block(s){A\n\n\\page(w){\n}\n"
        "\\heading(h,level:1){B}}}\n"};
    for (size_t i = 0; i < sizeof(headed) / sizeof(*headed); ++i)
    {
        CHECK(page_ids(headed[i], "@t/1 w"));
    }
    CHECK(page_ids("\\paginate(s){Text \\template(id:t) inline.}\n", "@s/1"));
    puts("PASS one language: located root refusals, ordinary main, explicit pages and flows, page "
         "order, written pages, removed spellings and flow refusals");
    return true;
}

/* A subject is written first without its name (LANGUAGE §2): that name is no option, refused at
 * its own bytes like any unknown one. A frame holding its own text needs no id (§5). */
static bool subjects_first(void)
{
    /* A subject named by its one name is the subject (LANGUAGE §2): the pages are those its
     * short form gives. */
    CHECK(page_ids("\\page(width:2in,id:p,height:2in){\n"
                   "  \\frame(x:0in,y:0in,id:f,width:1in,height:1in)\n}\n"
                   "\\story(through:[f],id:s){A}\n"
                   "\\paginate(id:t){B}\n",
                   "p @t/1"));

    static const struct
    {
        const char *text, *spelled;
    } named[] = {
        /* A name other than the subject's is no option. */
        {"\\artwork(id:a){\\frame(f,x:0in,y:0in,width:1in,height:1in){A}}\n", "id:a"},
        {"\\style(id:b,font-size:10pt)\n", "id:b"},
        {"\\font(name:\"F\",file:\"f.ttf\")\n", "name:\"F\""},
        {"\\use(name:h,file:\"styles/h.litryn\")\n", "name:h"},
    };

    for (size_t i = 0; i < sizeof(named) / sizeof(*named); ++i)
    {
        CHECK(refused_with_hint(named[i].text, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                                named[i].spelled, "no option"));
    }

    static const struct
    {
        const char *text, *spelled;
    } twice[] = {
        {"\\page(p,width:2in,id:q,height:2in)\n", "id:q"},
        {"\\paginate(id:t,id:u){A}\n", "id:u"},
        {"\\style(b,name:c,font-size:10pt)\n", "name:c"},
        {"\\page(p,width:2in,height:2in){\\image(\"x.png\",file:\"y.png\",x:0in,y:0in)}\n",
         "file:\"y"},
    };

    for (size_t i = 0; i < sizeof(twice) / sizeof(*twice); ++i)
    {
        fixture f = {0};
        CHECK(prepare(&f, twice[i].text));
        litryn_publishing_report r = {0};
        CHECK(built(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                      (litryn_source_id){91}, f.authored, NULL,
                                                      NULL, &r),
                    &r) == LITRYN_OK);
        const char *at = strstr(twice[i].text, twice[i].spelled);
        if (r.result || r.hint != LITRYN_PUBLISHING_HINT_SUBJECT_TWICE ||
            r.origin.start != (size_t)(at - twice[i].text))
        {
            fprintf(stderr, "hint %d at %zu: %s\n", (int)r.hint, r.origin.start, twice[i].text);
            return false;
        }
        destroy(&f);
    }
    /* Written first, each is its subject. */
    CHECK(page_ids("\\page(p,width:2in,height:2in){\n"
                   "  \\frame(f,x:0in,y:0in,width:1in,height:1in)\n}\n"
                   "\\story(s,through:[f]){A}\n"
                   "\\paginate(t){B}\n",
                   "p @t/1"));
    /* A frame holding its own text needs no id: each is a story of its own, under a name no
     * source can spell, so no list can name it. */
    const char own[] = "\\artwork(a){\\frame(x:0in,y:0in,width:1in,height:1in){Repeated}}\n"
                       "\\page(p,width:3in,height:3in,decorations:[a]){\n"
                       "  \\frame(x:0in,y:1in,width:1in,height:1in){One}\n"
                       "  \\frame(x:0in,y:2in,width:1in,height:1in){Two}\n"
                       "}\n";
    fixture f = {0};
    CHECK(prepare(&f, own));
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    CHECK(v.source_frame_count == 2 && v.furniture_count == 1);
    CHECK(!strcmp(v.furniture[0].id, "@frame1") &&
          !strcmp(litryn_publishing_frame_at(v.order, 0).id, "@frame2") &&
          !strcmp(litryn_publishing_frame_at(v.order, 1).id, "@frame3"));
    size_t placed = 0;
    for (size_t i = 0; i < v.single_story_count; ++i)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            placed += !strcmp(v.stories[i].id, k ? "@@frame3" : "@@frame2") &&
                      v.stories[i].first_frame == k;
        }
    }
    CHECK(placed == 2);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* Without text of its own a frame is read by a story's list, which names it: it needs its id.
     */
    CHECK(refused_with_hint("\\page(p,width:2in,height:2in){\n"
                            "  \\frame(x:0in,y:0in,width:1in,height:1in)\n}\n",
                            LITRYN_PUBLISHING_HINT_FRAME_OWNER,
                            "\\frame(x:0in,y:0in,width:1in,height:1in)", "text from one place"));
    puts("PASS subjects come first without their names; a frame with its own text needs no id");
    return true;
}

/* Omitted flow fields equal the spelled language defaults; a field overrides. */
static bool flow_geometry(void)
{
    const char *const sources[] = {
        "\\paginate(main){Prose.}\n",
        ("\\paginate(main,size:a4,margin:1in,columns:1,gutter:4mm){Prose.}\n"),
        "\\paginate(s,margin:(left:2in),columns:2,gutter:0.5in){P}\n"};
    const char *const ids[] = {"main", "main", "s"};
    litryn_publishing_sequence seen[3];
    for (size_t i = 0; i < 3; ++i)
    {
        fixture f = {0};
        CHECK(prepare(&f, sources[i]));
        litryn_publishing_report r = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.sequence_count == 1 &&
              v.story_count == 1 && v.page_count == 1 && v.frame_count == 1);
        seen[i] = v.sequences[0];
        CHECK(!strcmp(seen[i].id, ids[i]) && seen[i].story == 0 && v.stories[0].sequence == 0 &&
              seen[i].whole.length != 0);
        const litryn_publishing_frame *g = litryn_publishing_frame_at(v.order, 0).definition;
        CHECK(g->lengths[LITRYN_PUBLISHING_Y].absolute.numerator == 1 &&
              g->lengths[LITRYN_PUBLISHING_Y].absolute.denominator == 1);
        if (i < 2)
        {
            /* A4 less 1in margins: 796/127in by 1231/127in. */
            CHECK(g->lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator == 796 &&
                  g->lengths[LITRYN_PUBLISHING_WIDTH].absolute.denominator == 127 &&
                  g->lengths[LITRYN_PUBLISHING_HEIGHT].absolute.numerator == 1231 &&
                  g->lengths[LITRYN_PUBLISHING_HEIGHT].absolute.denominator == 127);
        }
        else
        {
            /* A4 less a 2in and a 1in margin: 669/127in. */
            CHECK(g->lengths[LITRYN_PUBLISHING_X].absolute.numerator == 2 && g->columns == 2 &&
                  g->lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator == 669 &&
                  g->lengths[LITRYN_PUBLISHING_WIDTH].absolute.denominator == 127);
        }
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    /* Field by field: a rational's padding bytes are not part of its value. */
    for (size_t l = 0; l < LITRYN_PUBLISHING_SEQUENCE_LENGTHS; ++l)
    {
        const litryn_quantity_length x = seen[0].lengths[l], y = seen[1].lengths[l];
        CHECK(x.absolute.numerator == y.absolute.numerator &&
              x.absolute.denominator == y.absolute.denominator &&
              x.absolute.negative == y.absolute.negative && x.em.numerator == y.em.numerator &&
              x.em.denominator == y.em.denominator && x.em.negative == y.em.negative);
    }
    CHECK(seen[0].columns == seen[1].columns);
    puts("PASS flow geometry: omitted fields take the language defaults; fields override");
    return true;
}

static bool generated_rows(void)
{
    const char text[] = "\\style(basic,font-size:12pt)\n"
                        "\\document(style:basic)\n"
                        "\\page(cover,width:6in,height:9in){\n"
                        "  \\image(\"images/map.png\",x:1in,y:1in,width:1in)\n"
                        "}\n"
                        "\\paginate(body,width:6in,height:9in,margin:1in,columns:2,gutter:0.5in){"
                        "Prose.}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    const unsigned counts[] = {4};
    litryn_publishing_occurrences resolved = {.counts = counts, .count = 1};
    litryn_publishing_report r = {0};
    litryn_result built;
    CHECK(build_files(litryn_allocator_system(), &f, text, &resolved, &r, &built) &&
          built == LITRYN_OK && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    CHECK(v.page_count == 5 && v.sequence_count == 1 && v.story_count == 1 &&
          !strcmp(litryn_publishing_page_at(v.order, 4).id, "@body/4") &&
          litryn_publishing_page_at(v.order, 4).occurrence == 4 &&
          litryn_publishing_page_definition_at(v.order, 4)->sequence == 0 &&
          v.sequences[0].story == 0 && v.sequences[0].occurrences == 4 &&
          !v.sequences[0].boundary_count && v.sequences[0].first_page == 1 &&
          v.images[0].page == 0);
    /* Generated body frames thread the story through each occurrence. */
    CHECK(v.source_frame_count == 0 && v.frame_count == 4 && v.stories[0].first_frame == 0);
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_publishing_frame_view position = litryn_publishing_frame_at(v.order, i);
        const litryn_publishing_frame *g = position.definition;
        CHECK(g->generated && position.page == 1 + i && position.occurrence == i + 1 &&
              g->columns == 2 && position.next == (i < 3 ? i + 1 : SIZE_MAX) &&
              g->lengths[LITRYN_PUBLISHING_X].absolute.numerator == 1 &&
              g->lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator == 4);
    }
    /* The first capacity: four occurrences and sixteen more; sizing doubles it while overset. */
    CHECK(litryn_publishing_sequence_capacity(&v, 0) == 4 + 16);
    litryn_publishing_report_destroy(&r);
    /* Counts below the minimum, the wrong count or more pages than can be numbered refuse. */
    const unsigned low[] = {0};
    resolved.counts = low;
    r = (litryn_publishing_report){0};
    CHECK(build_files(litryn_allocator_system(), &f, text, &resolved, &r, &built) &&
          built == LITRYN_ERROR_INVALID_ARGUMENT && !r.result);
    const unsigned many[] = {LITRYN_PUBLISHING_PAGE_NUMBERS};
    resolved.counts = many;
    CHECK(build_files(litryn_allocator_system(), &f, text, &resolved, &r, &built) &&
          built == LITRYN_ERROR_LIMIT && !r.result);
    resolved.count = 2;
    CHECK(build_files(litryn_allocator_system(), &f, text, &resolved, &r, &built) &&
          built == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Without resolved counts the flow has its minimum, one occurrence. */
    CHECK(build_named_files(&f, text, &r) && r.result);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    CHECK(v.sequences[0].occurrences == 1 && v.page_count == 2);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS generated rows: @flow/N pages and frames, minimum occurrences, resolved "
         "counts, capacity and ceilings");
    return true;
}

static bool apply_edit(fixture *f, const litryn_source_edit *edits, size_t count,
                       const char *expected)
{
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(litryn_source_apply(f->source, revision, edits, count) == LITRYN_OK);
    char actual[2048] = {0};
    const size_t length = litryn_source_length(f->source);
    CHECK(length < sizeof(actual));
    CHECK(litryn_source_copy(f->source, revision + 1, 0, length, actual) == LITRYN_OK);
    if (strcmp(actual, expected))
    {
        fprintf(stderr, "edited:\n%s\nexpected:\n%s\n", actual, expected);
    }
    CHECK(same(actual, expected));
    /* Cold reparse of the edited source still admits a complete graph. */
    fixture cold = {0};
    CHECK(prepare(&cold, actual));
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), cold.source,
                                            (litryn_source_id){91}, cold.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_report_destroy(&r);
    destroy(&cold);
    return true;
}

/* A generated page holds nothing authored but its decorations: a frame, graphic or image created
 * on one refuses and writes nothing (a page written in the paginate's text takes them instead). */
static bool generated_page_objects(void)
{
    const char text[] = "\\artwork(a){\\rectangle(x:0in,y:0in,width:1in,"
                        "height:1in,fill:(r:0,g:0,b:0))}\n"
                        "\\artwork(b){\\rectangle(x:0in,y:0in,width:1in,"
                        "height:1in,fill:(r:0,g:0,b:0))}\n"
                        "\\paginate(t,width:8in,height:10in,margin:1in,"
                        "decorations:(first:[a],rest:[b])){Text.}\n"
                        "\\story(s,through:[]){Side.}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    const unsigned counts[] = {3};
    const litryn_publishing_occurrences occurrences = {.counts = counts, .count = 1};
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, &occurrences, NULL,
                                            &r) == LITRYN_OK &&
          r.result && r.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_frame_create request = {
        .page = "@t/1", .story = "s", .id = "side", .columns = 1};
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
        request.lengths[i] =
            (litryn_quantity_length){.absolute = {i >= 2 ? 1u : 0u, 1, false}, .em = {0, 1, false}};
    char bytes[1152];
    bytes[0] = '!';
    litryn_publishing_frame_plan plan = {.count = 99};
    CHECK(litryn_publishing_create_frame(r.result, f.source, (litryn_source_id){91}, 1, &request,
                                         bytes, sizeof(bytes), &plan,
                                         true) == LITRYN_ERROR_INVALID_ARGUMENT &&
          plan.count == 99 && bytes[0] == '!');
    litryn_publishing_graphic graphic = {
        .id = "mark", .page_id = "@t/3", .kind = LITRYN_PUBLISHING_RECTANGLE};
    for (size_t i = 0; i < 5; ++i)
        graphic.lengths[i] =
            (litryn_quantity_length){.absolute = {i < 4 ? 1u : 0u, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic_plan gp = {.count = 99};
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &graphic, bytes,
                                         sizeof(bytes), &gp, true,
                                         LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
          gp.count == 99 && bytes[0] == '!');
    litryn_publishing_image image = image_request();
    image.page_id = "@t/3";
    litryn_publishing_image_plan ip = {.count = 99};
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_CREATE, &image, bytes, sizeof(bytes),
                                       &ip, true,
                                       LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
          ip.count == 99 && bytes[0] == '!');
    /* A page added from a generated page is designed, on its paginate's paper, in its unit. */
    litryn_publishing_frame_plan page = {.count = 99};
    CHECK(litryn_publishing_create_page(r.result, f.source, (litryn_source_id){91}, 1, "@t/1",
                                        bytes, sizeof(bytes), &page, true) == LITRYN_OK &&
          page.count == 1 && page.edits[0].insert_length < sizeof(bytes));
    char added[sizeof(bytes) + 1] = {0};
    memcpy(added, page.edits[0].insert, page.edits[0].insert_length);
    /* No decorations copied: a paginate's by-page record is no designed page's. */
    CHECK(holds(added, "\\page(width:8in,height:10in)"));
    CHECK(litryn_source_apply(f.source, 1, page.edits, page.count) == LITRYN_OK);
    {
        char grown[2048];
        const size_t length = litryn_source_length(f.source);
        CHECK(length < sizeof(grown) &&
              litryn_source_copy(f.source, 2, 0, length, grown) == LITRYN_OK);
        grown[length] = 0;
        CHECK(outcome(grown, LITRYN_PUBLISHING_READY));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

/* Planners address an id-less paginate or page by its internal id with the revision
 * (LANGUAGE §3): one written `\paginate{…}` takes its first option in a new list, one with
 * options but no subject takes another at the list's head, and no edit writes an id. */
static bool idless_producer_edits(void)
{
    static const char text[] = "\\artwork(folio){}\n"
                               "\\paginate{A}\n"
                               "\\paginate(width:4in){B}\n"
                               "\\page(width:4in,height:6in){}\n";

    static const struct
    {
        unsigned kind; /* 0 sequence_set, 1 page_numbering, 2 owner_decorations */
        const char *owner;
        unsigned field;
        const char *expected;
    } cases[] = {
        {0, "@paginate1", LITRYN_PUBLISHING_SEQUENCE_WIDTH,
         "\\artwork(folio){}\n\\paginate(width: 360pt){A}\n\\paginate(width:4in){B}\n"
         "\\page(width:4in,height:6in){}\n"},
        {0, "@paginate2", LITRYN_PUBLISHING_MARGIN_TOP,
         "\\artwork(folio){}\n\\paginate{A}\n\\paginate(margin:(top:5in),width:4in){B}\n"
         "\\page(width:4in,height:6in){}\n"},
        {1, "@paginate1", 1,
         "\\artwork(folio){}\n\\paginate(start: 3){A}\n\\paginate(width:4in){B}\n"
         "\\page(width:4in,height:6in){}\n"},
        {1, "@page1", 0,
         "\\artwork(folio){}\n\\paginate{A}\n\\paginate(width:4in){B}\n"
         "\\page(numbering:roman,width:4in,height:6in){}\n"},
        {2, "@paginate1", 0,
         "\\artwork(folio){}\n\\paginate(decorations: folio){A}\n\\paginate(width:4in){B}\n"
         "\\page(width:4in,height:6in){}\n"},
        {2, "@page1", 0,
         "\\artwork(folio){}\n\\paginate{A}\n\\paginate(width:4in){B}\n"
         "\\page(width:4in,height:6in, decorations: folio){}\n"},
    };

    const litryn_quantity_length five = {.absolute = {5, 1, false}, .em = {0, 1, false}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char bytes[512];
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, text));
        CHECK(build_named_files(&f, text, &r) && r.result);
        litryn_publishing_frame_plan plan = {0};
        litryn_result result = LITRYN_ERROR_INVALID_ARGUMENT;
        if (cases[i].kind == 0)
        {
            plan.count = 1;
            result = litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1,
                                                    cases[i].owner, cases[i].field, five, 0, bytes,
                                                    sizeof(bytes), &plan.edits[0]);
        }
        else if (cases[i].kind == 1)
        {
            plan.count = 1;
            const char *value = cases[i].field ? "3" : "roman";
            result = litryn_publishing_page_numbering(
                r.result, f.source, (litryn_source_id){91}, 1, cases[i].owner, cases[i].field,
                value, strlen(value), bytes, sizeof(bytes), &plan.edits[0]);
        }
        else
        {
            const char *const folio[] = {"folio"};
            result = litryn_publishing_owner_decorations(r.result, f.source, (litryn_source_id){91},
                                                         1, cases[i].owner, folio, 1, bytes,
                                                         sizeof(bytes), &plan);
        }
        if (result != LITRYN_OK)
        {
            fprintf(stderr, "id-less producer edit %zu returned %d\n", i, (int)result);
        }
        CHECK(result == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, cases[i].expected));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    /* Its one option removed, the list goes too: never `()`. */
    {
        static const char balanced[] = "\\paginate(column-balance: true){A}\n";
        char bytes[64];
        fixture f = {0};
        litryn_publishing_report r = {0};
        litryn_source_edit edit;
        CHECK(prepare(&f, balanced));
        CHECK(build_named_files(&f, balanced, &r) && r.result);
        CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1,
                                             "@paginate1", LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 1,
                                             (litryn_quantity_length){0}, 0, bytes, sizeof(bytes),
                                             &edit) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, "\\paginate{A}\n"));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS id-less producers: planners address @paginateN and @pageN and write no id");
    return true;
}

static bool flow_edits(void)
{
    char bytes[1024];
    litryn_source_edit edit;
    litryn_publishing_report r = {0};
    fixture f = {0};
    /* Field edits keep unrelated bytes, omitted defaults stay absent until set. */
    const char text[] = "\\paginate(t,width:8in,height:9in){A}\n"
                        "-- keep\n"
                        "\\paginate(u,width:8in,height:9in){B}\n";
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_source_edit both[2] = {{0}};
    char second[64];
    const litryn_quantity_length five = {.absolute = {5, 1, false}, .em = {0, 1, false}};
    const litryn_quantity_length half = {.absolute = {1, 2, false}, .em = {0, 1, false}};
    const litryn_quantity_length default_margin = {.absolute = {1, 1, false}, .em = {0, 1, false}};
    CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "u",
                                         LITRYN_PUBLISHING_SEQUENCE_WIDTH, five, 0, second,
                                         sizeof(second), &both[1]) == LITRYN_OK);
    CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                         LITRYN_PUBLISHING_MARGIN_TOP, half, 0, bytes,
                                         sizeof(bytes), &both[0]) == LITRYN_OK);
    /* An unchanged value, even an omitted default, is a no-op. */
    CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                         LITRYN_PUBLISHING_MARGIN_LEFT, default_margin, 0,
                                         bytes + 512, 64, &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    const litryn_quantity_length wide = {.absolute = {9, 1, false}, .em = {0, 1, false}};
    CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "u",
                                         LITRYN_PUBLISHING_MARGIN_LEFT, wide, 0, bytes + 512, 64,
                                         &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(apply_edit(&f, both, 2,
                     "\\paginate(t,margin:(top:0.5in),width:8in,height:9in){A}\n"
                     "-- keep\n"
                     "\\paginate(u,width:5in,height:9in){B}\n"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS flow edits: field edits keep unrelated bytes, defaults absent until set");
    return true;
}

/* The page box by edge (LANGUAGE §7): `bleed:` is Insets merged by edge from the document to
 * a paginate to a page, inside and outside by side; `slug:` is the document's; a page written in
 * a paginate's text on other paper places its paginate's decorations by its own boxes. */
static bool page_box_by_edge(void)
{
    fixture f = {0};
    litryn_publishing_report r = {0};
    litryn_publishing_view v;
    const char sided[] =
        "\\document(binding: left, bleed: (top: 1in/8, inside: 0in, outside: 1in/16), "
        "slug: 1in/4)\n"
        "\\paginate(t,width:6in,height:9in,bleed:(bottom:1in/4)){A\n\n"
        "\\page(w,width:4in,height:5in){}\n\nB}\n";
    CHECK(prepare(&f, sided));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result && r.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.page_count >= 2);
    for (size_t i = 0; i < v.page_count; ++i)
    {
        const litryn_publishing_page *page = litryn_publishing_page_definition_at(v.order, i);
        /* Top from the document, bottom from the paginate, outside 1/16 and inside none. */
        const bool left = page->side == LITRYN_PUBLISHING_SIDE_LEFT;
        CHECK(page->side != LITRYN_PUBLISHING_SIDE_NONE);
        CHECK(page->paper->bleed[0].absolute.numerator == 1 &&
              page->paper->bleed[0].absolute.denominator == 8);
        CHECK(page->paper->bleed[2].absolute.numerator == 1 &&
              page->paper->bleed[2].absolute.denominator == 4);
        CHECK(page->paper->bleed[left ? 3 : 1].absolute.numerator == 1 &&
              page->paper->bleed[left ? 3 : 1].absolute.denominator == 16);
        CHECK(!page->paper->bleed[left ? 1 : 3].absolute.numerator);
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(page->paper->slug[k].absolute.numerator == 1 &&
                  page->paper->slug[k].absolute.denominator == 4);
        }
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* A page written on other paper places its paginate's decorations itself. */
    const char other[] = "\\artwork(wash){\\rectangle(area: bleed, fill: black)}\n"
                         "\\paginate(t,width:6in,height:9in,bleed:(right:1in/8),"
                         "decorations:[wash]){A\n\n"
                         "\\page(w,width:4in,height:5in){}\n\nB}\n";
    CHECK(prepare(&f, other));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result && r.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    size_t written = SIZE_MAX;
    for (size_t i = 0; i < v.page_count; ++i)
    {
        if (!strcmp(litryn_publishing_page_at(v.order, i).id, "w"))
        {
            written = i;
        }
    }
    CHECK(written != SIZE_MAX &&
          litryn_publishing_page_definition_at(v.order, written)->decorated == SIZE_MAX);
    /* Its own wash is its bleed box: 4in wide plus its right edge; the paginate's, 6in plus. */
    size_t found = 0;
    for (size_t k = 0; k < v.placement_count; ++k)
    {
        const litryn_publishing_placement *row = &v.placements[k];
        const bool mine = v.nodes[row->node].owner ==
                          litryn_publishing_page_definition_at(v.order, written)->owner;
        CHECK(row->override_count == 1);
        const litryn_publishing_placement_override *o = &v.placement_overrides[row->first_override];
        CHECK(o->lengths[2].absolute.numerator == (mine ? 33u : 49u) &&
              o->lengths[2].absolute.denominator == 8);
        found += mine;
    }
    CHECK(found == 1 && v.placement_count == 2);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

/* `size:` names a paper; `margin:` is one length or a record of edges, each named edge replacing
 * the default and the rest kept (LANGUAGE §7). A page written in a paginate's text takes
 * its paper, margins and bleed unless it gives its own. */
static bool paper_and_margins(void)
{
    fixture f = {0};
    litryn_publishing_report r = {0};
    litryn_publishing_view v;
    const char text[] = "\\paginate(t,size:a4,margin:(top:2in),bleed:0.125in){A\n\n"
                        "\\page(w){}\n\nB}\n"
                        "\\paginate(u,size:letter,margin:1in){C}\n"
                        "\\page(p,size:a5,margin:(left:0.5in))\n";
    CHECK(prepare(&f, text));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result && r.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.sequence_count == 2);
    const litryn_quantity_length *t = v.sequences[0].lengths;
    CHECK(t[LITRYN_PUBLISHING_SEQUENCE_WIDTH].absolute.numerator == 1050 &&
          t[LITRYN_PUBLISHING_SEQUENCE_WIDTH].absolute.denominator == 127 &&
          t[LITRYN_PUBLISHING_SEQUENCE_HEIGHT].absolute.numerator == 1485);
    CHECK(t[LITRYN_PUBLISHING_MARGIN_TOP].absolute.numerator == 2 &&
          t[LITRYN_PUBLISHING_MARGIN_LEFT].absolute.numerator == 1 &&
          t[LITRYN_PUBLISHING_MARGIN_LEFT].absolute.denominator == 1);
    const litryn_quantity_length *u = v.sequences[1].lengths;
    CHECK(u[LITRYN_PUBLISHING_SEQUENCE_WIDTH].absolute.numerator == 17 &&
          u[LITRYN_PUBLISHING_SEQUENCE_WIDTH].absolute.denominator == 2 &&
          u[LITRYN_PUBLISHING_SEQUENCE_HEIGHT].absolute.numerator == 11);
    for (size_t i = LITRYN_PUBLISHING_MARGIN_TOP; i <= LITRYN_PUBLISHING_MARGIN_LEFT; ++i)
    {
        CHECK(u[i].absolute.numerator == 1 && u[i].absolute.denominator == 1);
    }
    for (size_t i = 0; i < v.page_count; ++i)
    {
        const litryn_publishing_page_view page_place = litryn_publishing_page_at(v.order, i);
        const litryn_publishing_page *page = page_place.definition;
        if (!strcmp(page_place.id, "w") || !strcmp(page_place.id, "@t/1"))
        {
            /* The paginate's paper, margins and bleed. */
            CHECK(page->paper->width.absolute.numerator == 1050 &&
                  page->paper->margins[0].absolute.numerator == 2 &&
                  page->paper->bleed[0].absolute.numerator == 1 &&
                  page->paper->bleed[0].absolute.denominator == 8);
        }
        if (!strcmp(page_place.id, "p"))
        {
            CHECK(page->paper->width.absolute.numerator == 740 &&
                  page->paper->height.absolute.numerator == 1050 &&
                  page->paper->margins[3].absolute.numerator == 1 &&
                  page->paper->margins[3].absolute.denominator == 2 &&
                  page->paper->margins[0].absolute.numerator == 185);
        }
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* A paper beside width or height, or no paper by that name; an edge twice, an edge that is
     * none, or inside beside right. A designed page takes what it does not
     * write of its paper from A4, as a paginate does. */
    CHECK(refused_with_hint("\\paginate(s,size:a4,width:5in){A}\n", LITRYN_PUBLISHING_HINT_SIZE,
                            "a4", "name a paper"));
    CHECK(refused_with_hint("\\paginate(s,size:a7){A}\n", LITRYN_PUBLISHING_HINT_SIZE, "a7",
                            "name a paper"));
    CHECK(refused_with_hint("\\paginate(s,margin:(top:1in,top:2in)){A}\n",
                            LITRYN_PUBLISHING_HINT_INSETS, "top:2in", "a margin, bleed"));
    CHECK(refused_with_hint("\\paginate(s,bleed:(left:1in,left:2in)){A}\n",
                            LITRYN_PUBLISHING_HINT_INSETS, "left:2in", "a margin, bleed"));
    CHECK(refused_with_hint("\\paginate(s,margin:(inside:1in,right:1in)){A}\n",
                            LITRYN_PUBLISHING_HINT_INSETS, "(inside:1in,right:1in)",
                            "never beside them"));
    CHECK(outcome("\\page(p,width:4in)\n", LITRYN_PUBLISHING_READY));
    /* The writer edits one edge: inside a record, by a new entry there, or by turning one length
     * into the record of all four. */
    const litryn_quantity_length two = {.absolute = {2, 1, false}, .em = {0, 1, false}};

    static const struct
    {
        const char *before, *after;
    } edits[] = {
        {"\\paginate(t,margin:(top:1in, left:3in)){A}\n",
         "\\paginate(t,margin:(top:2in, left:3in)){A}\n"},
        {"\\paginate(t,margin:(left:3in)){A}\n", "\\paginate(t,margin:(top:2in,left:3in)){A}\n"},
        {"\\paginate(t,margin:(left:30mm)){A}\n",
         "\\paginate(t,margin:(top:50.8mm,left:30mm)){A}\n"},
        {"\\paginate(t,margin:1in){A}\n",
         "\\paginate(t,margin:(top:2in,right:1in,bottom:1in,left:1in)){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit;
        CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                             LITRYN_PUBLISHING_MARGIN_TOP, two, 0, bytes,
                                             sizeof(bytes), &edit) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }

    /* One bleed edge, the right one (LANGUAGE §7): the same three ways, and no change when
     * equal; an edge an inside or outside entry decides refuses. */
    static const struct
    {
        const char *before, *after;
        litryn_result expected;
    } bleeds[] = {
        {"\\paginate(t,bleed:(right:1in, left:3in)){A}\n",
         "\\paginate(t,bleed:(right:2in, left:3in)){A}\n", LITRYN_OK},
        {"\\paginate(t){A}\n", "\\paginate(t, bleed: (right: 144pt)){A}\n", LITRYN_OK},
        {"\\paginate(t,bleed:1in){A}\n",
         "\\paginate(t,bleed:(top:1in,right:2in,bottom:1in,left:1in)){A}\n", LITRYN_OK},
        {"\\paginate(t,bleed:(right:2in)){A}\n", "\\paginate(t,bleed:(right:2in)){A}\n", LITRYN_OK},
        {"\\document(binding:left)\n\\paginate(t,bleed:(outside:1in)){A}\n", NULL,
         LITRYN_ERROR_RELATIONSHIP},
    };

    for (size_t i = 0; i < sizeof(bleeds) / sizeof(*bleeds); ++i)
    {
        CHECK(prepare(&f, bleeds[i].before));
        CHECK(build_named_files(&f, bleeds[i].before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit;
        CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                             LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 3, two, 0, bytes,
                                             sizeof(bytes), &edit) == bleeds[i].expected);
        CHECK(!bleeds[i].after || edit.insert_length || edit.delete_length ||
              !strcmp(bleeds[i].before, bleeds[i].after));
        CHECK(!bleeds[i].after || !(edit.insert_length || edit.delete_length) ||
              apply_edit(&f, &edit, 1, bleeds[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    /* Under a named paper, width and height are the paper's. */
    CHECK(prepare(&f, "\\paginate(t,size:a4){A}\n"));
    CHECK(build_named_files(&f, "\\paginate(t,size:a4){A}\n", &r) && r.result);
    {
        char bytes[256];
        litryn_source_edit edit;
        const litryn_quantity_length five = {.absolute = {5, 1, false}, .em = {0, 1, false}};
        CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                             LITRYN_PUBLISHING_SEQUENCE_WIDTH, five, 0, bytes,
                                             sizeof(bytes), &edit) == LITRYN_ERROR_RELATIONSHIP);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);

    /* A named paper from Properties (field + 6, 1 to 8 a3 to tabloid, 0 none): replaced, added,
     * removed with its list when it is the only option, unchanged when equal; on a paginate
     * writing its width or height, written in place of the first and the other removed, in one
     * edit keeping the bytes between and the colon's spacing (None there changes nothing); a
     * comment in them refused with its problem; past tabloid invalid. */
    static const struct
    {
        const char *before, *after;
        unsigned paper;
        litryn_result expected;
    } papers[] = {
        {"\\paginate(t,size:a4){A}\n", "\\paginate(t,size:letter){A}\n", 6, LITRYN_OK},
        {"\\paginate(t,columns:2){A}\n", "\\paginate(t,size:a5,columns:2){A}\n", 3, LITRYN_OK},
        {"\\paginate(t, size: a3, columns: 2){A}\n", "\\paginate(t, columns: 2){A}\n", 0,
         LITRYN_OK},
        {"\\paginate(t,size:a6){A}\n", "\\paginate(t,size:a6){A}\n", 4, LITRYN_OK},
        {"\\paginate(t){A}\n", "\\paginate(t){A}\n", 0, LITRYN_OK},
        {"\\paginate(t,width:4in){A}\n", "\\paginate(t,size:a4){A}\n", 2, LITRYN_OK},
        {"\\paginate(t,height:4in){A}\n", "\\paginate(t,height:4in){A}\n", 0, LITRYN_OK},
        {"\\paginate(t, columns: 2, height: 9in, gutter: 1pc, width: 6in){A}\n",
         "\\paginate(t, columns: 2, size: letter, gutter: 1pc){A}\n", 6, LITRYN_OK},
        {"\\paginate(t,width:4in -- narrow\n,height:5in){A}\n",
         "\\paginate(t,size:a3 -- narrow\n){A}\n", 1, LITRYN_OK},
        {"\\paginate(t,height:5in,width: -- narrow\n4in){A}\n", NULL, 1,
         LITRYN_ERROR_INVALID_ARGUMENT},
        {"\\paginate(t){A}\n", NULL, 9, LITRYN_ERROR_INVALID_ARGUMENT},
        /* Under the document's paper the paginate gains its own; None leaves the document's. */
        {"\\document(size:a5)\n\\paginate(t){A}\n",
         "\\document(size:a5)\n"
         "\\paginate(t, size: a4){A}\n",
         2, LITRYN_OK},
        {"\\document(size:a5)\n\\paginate(t){A}\n",
         "\\document(size:a5)\n"
         "\\paginate(t, size: a5){A}\n",
         3, LITRYN_OK},
        {"\\document(size:a5)\n\\paginate(t){A}\n", "\\document(size:a5)\n\\paginate(t){A}\n", 0,
         LITRYN_OK},
    };

    for (size_t i = 0; i < sizeof(papers) / sizeof(*papers); ++i)
    {
        CHECK(prepare(&f, papers[i].before));
        CHECK(build_named_files(&f, papers[i].before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit = {0};
        const litryn_result got =
            litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                           LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6, two,
                                           papers[i].paper, bytes, sizeof(bytes), &edit);
        if (got != papers[i].expected)
            fprintf(stderr, "named paper %zu: %d\n", i, (int)got);
        CHECK(got == papers[i].expected);
        /* Only the comment's refusal has a problem. */
        CHECK(litryn_publishing_paper_problem(r.result, f.source, 1, "t") ==
              (strstr(papers[i].before, ": --")
                   ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAPER_COMMENT
                   : 0u));
        CHECK(!papers[i].after || edit.insert_length || edit.delete_length ||
              !strcmp(papers[i].before, papers[i].after));
        CHECK(!papers[i].after || !(edit.insert_length || edit.delete_length) ||
              apply_edit(&f, &edit, 1, papers[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }

    /* A length in the unit typed when exact in it; one with no unit typed in points, else
     * millimetres, else inches, else as the exact quotient (LANGUAGE §4). */
    static const struct
    {
        litryn_u64 numerator, denominator;
        unsigned unit;
        const char *spelled;
    } units[] = {
        {17, 2, LITRYN_PUBLISHING_UNIT_IN, "8.5in"},
        {17, 2, LITRYN_PUBLISHING_UNIT_DERIVED, "612pt"},
        {7, 36, LITRYN_PUBLISHING_UNIT_PT, "14pt"},
        {7, 36, LITRYN_PUBLISHING_UNIT_DERIVED, "14pt"},
        {7, 36, LITRYN_PUBLISHING_UNIT_IN, "14pt"}, /* No decimal in inches. */
        {5, 127, LITRYN_PUBLISHING_UNIT_MM, "1mm"},
        {5, 127, LITRYN_PUBLISHING_UNIT_DERIVED, "1mm"},
        {50, 127, LITRYN_PUBLISHING_UNIT_CM, "1cm"},
        {1, 6, LITRYN_PUBLISHING_UNIT_PC, "1pc"},
        {1, 7, LITRYN_PUBLISHING_UNIT_DERIVED, "1in / 7"},
        {1, 1000, LITRYN_PUBLISHING_UNIT_DERIVED, "0.072pt"},
        {1, 1024, LITRYN_PUBLISHING_UNIT_DERIVED, "1in / 1024"},
    };

    for (size_t i = 0; i < sizeof(units) / sizeof(*units); ++i)
    {
        const char before[] = "\\paginate(t){A}\n";
        char after[64];
        snprintf(after, sizeof(after), "\\paginate(t, gutter: %s){A}\n", units[i].spelled);
        CHECK(prepare(&f, before));
        CHECK(build_named_files(&f, before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit = {0};
        const litryn_quantity_length value = {
            .absolute = {units[i].numerator, units[i].denominator, false}, .em = {0, 1, false}};
        CHECK(litryn_publishing_sequence_set(r.result, f.source, (litryn_source_id){91}, 1, "t",
                                             LITRYN_PUBLISHING_SEQUENCE_GUTTER, value,
                                             units[i].unit, bytes, sizeof(bytes),
                                             &edit) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS paper and margins: named papers, edge records, inherited by written pages, edited, "
         "the named paper set and removed, a length in the unit typed");
    return true;
}

/* OpenType style properties through the style-property planner (LANGUAGE §6): replaced,
 * added and removed by their spelling; a word a property does not take changes nothing. */
static bool opentype_style_plans(void)
{
    static const struct
    {
        litryn_presentation_property field;
        bool inherit;
        const char *value, *after;
    } edits[] = {
        {LITRYN_PRESENTATION_FIGURES, false, "lining",
         "\\style(s,figures:lining)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_CAPS, false, "small",
         "\\style(s,caps:small,figures:oldstyle)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_CAPS, false, "all",
         "\\style(s,caps:all,figures:oldstyle)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_STYLISTIC_SETS, false, "[1, 3]",
         "\\style(s,stylistic-sets:[1,3],figures:oldstyle)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_LIGATURES, false, "false",
         "\\style(s,ligatures:false,figures:oldstyle)\n\\paginate(t){A}\n"},
        /* The other OpenType tags, as source lists them; `[]` none. */
        {LITRYN_PRESENTATION_FEATURES, false, "[\"zero\", \"-calt\"]",
         "\\style(s,features:[\"zero\",\"-calt\"],figures:oldstyle)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_FEATURES, false, "[]",
         "\\style(s,features:[],figures:oldstyle)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_FIGURES, true, "", "\\style(s)\n\\paginate(t){A}\n"},
    };

    const char before[] = "\\style(s,figures:oldstyle)\n\\paginate(t){A}\n";
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, before));
        CHECK(build_named_files(&f, before, &r) && r.result);
        const litryn_publishing_property_change change = {.field = edits[i].field,
                                                          .inherit = edits[i].inherit,
                                                          .text =
                                                              (const unsigned char *)edits[i].value,
                                                          .length = strlen(edits[i].value)};
        char bytes[640];
        litryn_publishing_style_plan plan = {0};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }

    static const struct
    {
        litryn_presentation_property field;
        const char *value;
    } refused[] = {{LITRYN_PRESENTATION_FIGURES, "tall"},
                   {LITRYN_PRESENTATION_CAPS, "loud"},
                   {LITRYN_PRESENTATION_KERNING, "optically"},
                   {LITRYN_PRESENTATION_SWASH, "yes"},
                   {LITRYN_PRESENTATION_STYLISTIC_SETS, "[21]"},
                   {LITRYN_PRESENTATION_STYLISTIC_SETS, "[1,3]"},
                   {LITRYN_PRESENTATION_FEATURES, "[\"liga\"]"},
                   {LITRYN_PRESENTATION_FEATURES, "[\"zero\", \"zero\"]"},
                   {LITRYN_PRESENTATION_FEATURES, "[\"zer\"]"},
                   {LITRYN_PRESENTATION_FEATURES, "[\"zero\",\"case\"]"},
                   {LITRYN_PRESENTATION_FEATURES, "[zero]"},
                   {LITRYN_PRESENTATION_FEATURES, "\"zero\""},
                   {LITRYN_PRESENTATION_FEATURES, "[\"zero\", ]"}};

    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, before));
    CHECK(build_named_files(&f, before, &r) && r.result);
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        const litryn_publishing_property_change change = {
            .field = refused[i].field,
            .text = (const unsigned char *)refused[i].value,
            .length = strlen(refused[i].value)};
        char bytes[64] = "untouched";
        litryn_publishing_style_plan plan = {.count = 99};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes),
                                               &plan) == LITRYN_ERROR_INVALID_ARGUMENT &&
              plan.count == 99 && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS OpenType style plans: set, added, removed, refused");
    return true;
}

/* The character transforms (LANGUAGE §6) through the style-property planner, spelled as source
 * writes them: set, replaced and removed; a spelling of another unit or outside the range changes
 * nothing. */
static bool transform_style_plans(void)
{
    static const struct
    {
        litryn_presentation_property field;
        bool inherit;
        const char *before, *value, *after;
    } edits[] = {
        {LITRYN_PRESENTATION_BASELINE_SHIFT, false, "\\style(s)\n\\paginate(t){A}\n", "-2.5pt",
         "\\style(s, baseline-shift: -2.5pt)\n"
         "\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, false,
         "\\style(s,baseline-shift:2pt)\n\\paginate(t){A}\n", "0.33em",
         "\\style(s,baseline-shift:0.33em)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, false,
         "\\style(s,tracking:0.05em)\n\\paginate(t){A}\n", "82%",
         "\\style(s,horizontal-scale:82%,tracking:0.05em)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_VERTICAL_SCALE, false, "\\style(s)\n\\paginate(t){A}\n", "1000%",
         "\\style(s, vertical-scale: 1000%)\n"
         "\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_SLANT, false, "\\style(s,slant:12deg)\n\\paginate(t){A}\n", "-85deg",
         "\\style(s,slant:-85deg)\n\\paginate(t){A}\n"},
        {LITRYN_PRESENTATION_SLANT, true, "\\style(s,slant:12deg)\n\\paginate(t){A}\n", "",
         "\\style(s)\n\\paginate(t){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        const litryn_publishing_property_change change = {.field = edits[i].field,
                                                          .inherit = edits[i].inherit,
                                                          .text =
                                                              (const unsigned char *)edits[i].value,
                                                          .length = strlen(edits[i].value)};
        char bytes[640];
        litryn_publishing_style_plan plan = {0};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }

    static const struct
    {
        litryn_presentation_property field;
        const char *value;
    } refused[] = {
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "1000.5pt"},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "-101em"},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "2mm"},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "50%"},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "pt"},
        {LITRYN_PRESENTATION_BASELINE_SHIFT, "2.pt"},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "0%"},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "0.5%"},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "-50%"},
        {LITRYN_PRESENTATION_HORIZONTAL_SCALE, "80"},
        {LITRYN_PRESENTATION_VERTICAL_SCALE, "1000.1%"},
        {LITRYN_PRESENTATION_VERTICAL_SCALE, "1.5"},
        {LITRYN_PRESENTATION_SLANT, "86deg"},
        {LITRYN_PRESENTATION_SLANT, "12"},
        {LITRYN_PRESENTATION_SLANT, "--5deg"},
        {LITRYN_PRESENTATION_SLANT, "0.0000001deg"},
    };

    const char before[] = "\\style(s,slant:12deg)\n\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, before));
    CHECK(build_named_files(&f, before, &r) && r.result);
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        const litryn_publishing_property_change change = {
            .field = refused[i].field,
            .text = (const unsigned char *)refused[i].value,
            .length = strlen(refused[i].value)};
        char bytes[64] = "untouched";
        litryn_publishing_style_plan plan = {.count = 99};
        if (litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                             change, bytes, sizeof(bytes),
                                             &plan) != LITRYN_ERROR_INVALID_ARGUMENT)
        {
            fprintf(stderr, "transform %s was admitted\n", refused[i].value);
            return false;
        }
        CHECK(plan.count == 99 && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS character transform style plans: set, replaced, removed, refused");
    return true;
}

/* `tracking` (LANGUAGE §6) through the style-property planner, spelled as source writes it:
 * set, replaced and removed; a spelling that is not an em length from -0.1em to 1em changes
 * nothing. */
static bool tracking_style_plans(void)
{
    static const struct
    {
        bool inherit;
        const char *before, *value, *after;
    } edits[] = {
        {false, "\\style(s,figures:oldstyle)\n\\paginate(t){A}\n", "0.05em",
         "\\style(s,tracking:0.05em,figures:oldstyle)\n\\paginate(t){A}\n"},
        {false, "\\style(s,tracking:0.05em)\n\\paginate(t){A}\n", "-0.1em",
         "\\style(s,tracking:-0.1em)\n\\paginate(t){A}\n"},
        {false, "\\style(s,tracking:0.05em)\n\\paginate(t){A}\n", "1em",
         "\\style(s,tracking:1em)\n\\paginate(t){A}\n"},
        {true, "\\style(s,tracking:0.05em)\n\\paginate(t){A}\n", "",
         "\\style(s)\n\\paginate(t){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_TRACKING,
                                                          .inherit = edits[i].inherit,
                                                          .text =
                                                              (const unsigned char *)edits[i].value,
                                                          .length = strlen(edits[i].value)};
        char bytes[640];
        litryn_publishing_style_plan plan = {0};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    static const char *const refused[] = {"0.2",     "1pt",         "1.01em",  "-0.11em",
                                          "0.05 em", ".05em",       "0.em",    "em",
                                          "+0.1em",  "0.0000001em", "--0.1em", "0.05emx"};
    const char before[] = "\\style(s,tracking:0.05em)\n\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, before));
    CHECK(build_named_files(&f, before, &r) && r.result);
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_TRACKING,
                                                          .text = (const unsigned char *)refused[i],
                                                          .length = strlen(refused[i])};
        char bytes[64] = "untouched";
        litryn_publishing_style_plan plan = {.count = 99};
        if (litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                             change, bytes, sizeof(bytes),
                                             &plan) != LITRYN_ERROR_INVALID_ARGUMENT)
        {
            fprintf(stderr, "tracking %s was admitted\n", refused[i]);
            return false;
        }
        CHECK(plan.count == 99 && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS tracking style plans: set, replaced, removed, refused");
    return true;
}

/* Text `overprint` (LANGUAGE §5) through the style-property planner, spelled as source writes
 * it: set, replaced and removed; a word that is no overprint changes nothing. */
static bool overprint_style_plans(void)
{
    static const struct
    {
        bool inherit;
        const char *before, *value, *after;
    } edits[] = {
        {false, "\\style(s, font-size: 13pt, color: black)\n\\paginate(t){A}\n", "fill",
         "\\style(s, overprint: fill, font-size: 13pt, color: black)\n\\paginate(t){A}\n"},
        {false, "\\style(s,overprint:fill)\n\\paginate(t){A}\n", "none",
         "\\style(s,overprint:none)\n\\paginate(t){A}\n"},
        {false, "\\style(s,overprint:fill)\n\\paginate(t){A}\n", "both",
         "\\style(s,overprint:both)\n\\paginate(t){A}\n"},
        {true, "\\style(s,overprint:stroke)\n\\paginate(t){A}\n", "",
         "\\style(s)\n\\paginate(t){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_OVERPRINT,
                                                          .inherit = edits[i].inherit,
                                                          .text =
                                                              (const unsigned char *)edits[i].value,
                                                          .length = strlen(edits[i].value)};
        char bytes[640];
        litryn_publishing_style_plan plan = {0};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    static const char *const refused[] = {"maybe", "true", "1", "Fill", "fill ", "", "nonee"};
    const char before[] = "\\style(s,overprint:fill)\n\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, before));
    CHECK(build_named_files(&f, before, &r) && r.result);
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_OVERPRINT,
                                                          .text = (const unsigned char *)refused[i],
                                                          .length = strlen(refused[i])};
        char bytes[64] = "untouched";
        litryn_publishing_style_plan plan = {.count = 99};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes),
                                               &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan.count == 99 && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS overprint style plans: set, replaced, removed, refused");
    return true;
}

/* `text-stroke` (LANGUAGE §5) through the style-property planner, spelled as source writes it:
 * a line record, a paint and `none` set and replaced, and removed; a Boolean, which a text line
 * takes and a stroke does not, or a spelling that is no value changes nothing. */
static bool text_stroke_style_plans(void)
{
    static const struct
    {
        bool inherit;
        const char *before, *value, *after;
    } edits[] = {
        {false, "\\style(s, font-size: 13pt)\n\\paginate(t){A}\n", "(paint: black, width: 0.5pt)",
         "\\style(s, text-stroke: (paint: black, width: 0.5pt), font-size: 13pt)\n"
         "\\paginate(t){A}\n"},
        {false, "\\style(s,text-stroke:black)\n\\paginate(t){A}\n", "(width: 1pt, join: round)",
         "\\style(s,text-stroke:(width:1pt,join:round))\n"
         "\\paginate(t){A}\n"},
        {false, "\\style(s,text-stroke:black)\n\\paginate(t){A}\n", "none",
         "\\style(s,text-stroke:none)\n\\paginate(t){A}\n"},
        {true, "\\style(s,text-stroke:(width:2pt))\n\\paginate(t){A}\n", "",
         "\\style(s)\n\\paginate(t){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_TEXT_STROKE,
                                                          .inherit = edits[i].inherit,
                                                          .text =
                                                              (const unsigned char *)edits[i].value,
                                                          .length = strlen(edits[i].value)};
        char bytes[640];
        litryn_publishing_style_plan plan = {0};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    static const char *const refused[] = {"true",        "false", "",      " black",
                                          "(width: 1pt", "a\"b",  "black;"};
    const char before[] = "\\style(s,text-stroke:black)\n\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, before));
    CHECK(build_named_files(&f, before, &r) && r.result);
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_TEXT_STROKE,
                                                          .text = (const unsigned char *)refused[i],
                                                          .length = strlen(refused[i])};
        char bytes[64] = "untouched";
        litryn_publishing_style_plan plan = {.count = 99};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes),
                                               &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan.count == 99 && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS text-stroke style plans: set, replaced, removed, refused");
    return true;
}

/* `math-font` (LANGUAGE §6) through the style-property planner: a family name written as a
 * quoted string, as `font-family`, set, replaced and removed; no family is refused. */
static bool math_font_style_plans(void)
{
    static const struct
    {
        bool inherit;
        const char *before, *value, *after;
    } edits[] = {
        {false, "\\style(s,font-size:9pt)\n\\paginate(t){A}\n", "STIX Two Math",
         "\\style(s,math-font:\"STIX Two Math\",font-size:9pt)\n\\paginate(t){A}\n"},
        {false, "\\style(s,math-font:\"STIX Two Math\")\n\\paginate(t){A}\n", "House \"Math\"",
         "\\style(s,math-font:\"House \\\"Math\\\"\")\n\\paginate(t){A}\n"},
        {true, "\\style(s,math-font:\"STIX Two Math\")\n\\paginate(t){A}\n", "",
         "\\style(s)\n\\paginate(t){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        const litryn_publishing_property_change change = {.field = LITRYN_PRESENTATION_MATH_FONT,
                                                          .inherit = edits[i].inherit,
                                                          .text =
                                                              (const unsigned char *)edits[i].value,
                                                          .length = strlen(edits[i].value)};
        char bytes[640];
        litryn_publishing_style_plan plan = {0};
        CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                               change, bytes, sizeof(bytes), &plan) == LITRYN_OK);
        CHECK(apply_edit(&f, plan.edits, plan.count, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    const char before[] = "\\style(s)\n\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, before));
    CHECK(build_named_files(&f, before, &r) && r.result);
    const litryn_publishing_property_change change = {
        .field = LITRYN_PRESENTATION_MATH_FONT, .text = (const unsigned char *)"", .length = 0};
    char bytes[64] = "untouched";
    litryn_publishing_style_plan plan = {.count = 99};
    CHECK(litryn_publishing_style_property(r.result, f.source, (litryn_source_id){91}, 1, "s",
                                           change, bytes, sizeof(bytes),
                                           &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(plan.count == 99 && !strcmp(bytes, "untouched"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS math-font style plans: set, replaced, removed, refused");
    return true;
}

/* Swatches: a drawn shape's fill, or a line's stroke paint, becomes a named colour, written where
 * none is; a named colour has no channels for a graphic edit to rewrite (a relationship), and an
 * unknown name or a gradient as a stroke changes nothing. */
static bool graphic_paint_plans(void)
{
    const char text[] = "\\let(rust:(r:180,g:80,b:40),side:1in,sky:\\linear-gradient([rust,white]),"
                        "o:\\ellipse(width:1in,height:1in))\n"
                        "\\page(p1,width:8in,height:10in){\n"
                        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:1,g:2,b:3))\n"
                        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n"
                        "\\ellipse(x:1in,y:1in,width:1in,height:1in,stroke:black)\n"
                        "\\line(x:1in,y:1in,to:(x:1in,y:1in))\n"
                        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(width:2pt))\n"
                        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:black,width:2pt))\n"
                        "\\path{\\to(x:1in,y:1in)}\n"
                        "\\path(stroke:black){\\to(x:1in,y:1in)}\n"
                        "\\o(fill:(r:1,g:2,b:3))\n"
                        "\\o(x:1in)\n"
                        "\\o\n"
                        "\\union{\\o \\o(x:1in)}\n"
                        "}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 12);
    char keys[12][24]; /* Each `#N`. */
    for (size_t i = 0; i < 12; ++i)
    {
        snprintf(keys[i], sizeof(keys[i]), "%s", graphic_key(&v, i));
    }
    char bytes[64] = "untouched";
    litryn_source_edit edit = {.insert_length = 9};
    CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, keys[1],
                                          "rust", bytes, sizeof(bytes), &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    /* A gradient paints a line's stroke as it fills a shape (LANGUAGE §5). */
    CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, keys[5],
                                          "sky", bytes, sizeof(bytes), &edit) == LITRYN_OK &&
          edit.insert_length == 3 && !memcmp(bytes, "sky", 3));
    memcpy(bytes, "untouched", 10);
    /* An unknown colour, a length and a name that is no shape. */
    const char *const refused[][2] = {
        {keys[0], "rust2"}, {keys[0], "side"}, {"q", "rust"}, {"#99", "rust"}};
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1,
                                              refused[i][0], refused[i][1], bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !strcmp(bytes, "untouched"));
    }
    /* A graphic edit that changes a named colour's channels is a relationship. */
    litryn_publishing_graphic request = v.graphics[1];
    request.id = graphic_key(&v, 1);
    request.rgb[0] = 9;
    litryn_publishing_graphic_plan plan = {0};
    char plan_bytes[512];
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &request, plan_bytes,
                                         sizeof(plan_bytes), &plan, true,
                                         LITRYN_FORM_EXACT) == LITRYN_ERROR_RELATIONSHIP);
    /* A path's outline is its segments: a graphic edit refuses it, creating or updating; it
     * moves by the page tree's translate. */
    request = v.graphics[6];
    request.id = graphic_key(&v, 6);
    request.lengths[0].absolute.numerator = 2;
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &request, plan_bytes,
                                         sizeof(plan_bytes), &plan, true,
                                         LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    request.id = "";
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &request, plan_bytes,
                                         sizeof(plan_bytes), &plan, true,
                                         LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    static const char *const painted[] = {
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n",
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n",
        "\\ellipse(fill:sky,x:1in,y:1in,width:1in,height:1in,stroke:black)\n",
        "\\line(stroke:rust,x:1in,y:1in,to:(x:1in,y:1in))\n",
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:rust,width:2pt))\n",
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:rust,width:2pt))\n",
        /* A path with no option list gains one; a path's fill is written as a rectangle's. */
        "\\path(fill: rust){\\to(x:1in,y:1in)}\n",
        "\\path(fill:rust,stroke:black){\\to(x:1in,y:1in)}\n",
        /* A drawn outline's fill likewise, replaced or added; with no option list, a list of its
         * own after its name, before a boolean's body. */
        "\\o(fill:rust)\n", "\\o(fill:rust,x:1in)\n", "\\o(fill: rust)\n",
        "\\union(fill: rust){\\o \\o(x:1in)}\n"};
    for (size_t i = 0; i < 12; ++i)
    {
        if (i == 1)
        {
            continue;
        }
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, text));
        CHECK(build_named_files(&g, text, &built) && built.result);
        CHECK(litryn_publishing_graphic_paint(built.result, g.source, (litryn_source_id){91}, 1,
                                              keys[i], i == 2 ? "sky" : "rust", bytes,
                                              sizeof(bytes), &edit) == LITRYN_OK);
        char expected[1024] = {0};
        const char *line = text;
        for (size_t k = 0; k < 2 + i; ++k)
        {
            line = strchr(line, '\n') + 1;
        }
        memcpy(expected, text, (size_t)(line - text));
        strcat(expected, painted[i]);
        strcat(expected, strchr(line, '\n') + 1);
        CHECK(apply_edit(&g, &edit, 1, expected));
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS graphic paint plans: a swatch names the fill or the stroke's paint; named colours "
         "keep their channels");
    return true;
}

/* Fill none (LANGUAGE §5, §6): the shape's own fill goes, so a shape with no stroke draws its
 * default outline again; where a style gives a fill beneath, `none` is written to cover it. */
static bool fill_none_plans(void)
{
#define PLACED "x:1in,y:1in,width:1in,height:1in"

    static const struct
    {
        const char *line, *expected; /* NULL: no edit. */
        unsigned box;                /* One more than the box edit's field, or the fill command. */
        const char *style;           /* Declared besides the four below, or "". */
    } cases[] = {
        {"\\rectangle(" PLACED ",fill:rust)", "\\rectangle(" PLACED ")", 0, ""},
        {"\\rectangle(fill: rust, " PLACED ")", "\\rectangle(" PLACED ")", 0, ""},
        {"\\ellipse(" PLACED ",fill:(r:1,g:2,b:3),stroke:rust)",
         "\\ellipse(" PLACED ",stroke:rust)", 0, ""},
        {"\\path(fill: rust, stroke: rust){\\to(x:1in,y:1in)}",
         "\\path(stroke: rust){\\to(x:1in,y:1in)}", 0, ""},
        {"\\o(x:1in,fill:sky)", "\\o(x:1in)", 0, ""},
        /* Its one option, with the list; the first, before others on lines of their own. */
        {"\\o(fill: sky)", "\\o", 0, ""},
        {"\\path(fill:rust){\\to(x:1in,y:1in)}", "\\path{\\to(x:1in,y:1in)}", 0, ""},
        {"\\rectangle(fill: rust, \n    " PLACED "\n)", "\\rectangle(\n    " PLACED "\n)", 0, ""},
        {"\\rectangle(\n    fill: rust,\n    " PLACED ")", "\\rectangle(\n    " PLACED ")", 0, ""},
        /* Beneath it a style's fill, by name, through a base, or by a `for:` style. */
        {"\\rectangle(" PLACED ",style:card,fill:rust)",
         "\\rectangle(" PLACED ",style:card,fill:none)", 0, ""},
        {"\\rectangle(" PLACED ",style:based,fill:rust)",
         "\\rectangle(" PLACED ",style:based,fill:none)", 0, ""},
        {"\\ellipse(" PLACED ",fill:rust)", "\\ellipse(" PLACED ",fill:none)", 0,
         "\\style(for:\\ellipse,fill:black)\n"},
        {"\\rectangle(" PLACED ",style:card)", "\\rectangle(fill:none," PLACED ",style:card)", 0,
         ""},
        /* A style that gives no fill covers nothing. */
        {"\\rectangle(" PLACED ",style:lined,fill:rust)", "\\rectangle(" PLACED ",style:lined)", 0,
         ""},
        /* Nothing to take away. */
        {"\\rectangle(" PLACED ")", NULL, 0, ""},
        {"\\rectangle(" PLACED ",style:bare)", NULL, 0, ""},
        {"\\rectangle(" PLACED ",style:card,fill:none)", NULL, 0, ""},
        {"\\path{\\to(x:1in,y:1in)}", NULL, 0, ""},
        /* Each box part writes none, irrespective of its style. */
        {"\\frame(b," PLACED ",style:card,fill:rust){B}",
         "\\frame(b," PLACED ",style:card,fill:none){B}", 1, ""},
        {"\\frame(b," PLACED ",style:lined,fill:rust){B}",
         "\\frame(b," PLACED ",style:lined,fill:none){B}", 1, ""},
        {"\\rectangle(" PLACED ",style:lined,fill:rust,stroke:black)",
         "\\rectangle(" PLACED ",style:lined,fill:rust,stroke:none)", 2, ""},
        {"\\rectangle(" PLACED ",style:lined,fill:rust,stroke:(top:black))",
         "\\rectangle(" PLACED ",style:lined,fill:rust,stroke:(top:none))", 5, ""},
        {"\\rectangle(" PLACED ",style:card,stroke:black)",
         "\\rectangle(" PLACED ",style:card,stroke:none)", 2, ""}};

#undef PLACED
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char text[1024], expected[1024];
        static const char layout[] =
            "\\let(rust:(r:180,g:80,b:40),sky:\\linear-gradient([rust,white]),"
            "o:\\ellipse(width:1in,height:1in))\n"
            "\\style(card,fill:black)\n\\style(based,base:card)\n\\style(lined,stroke:rust)\n"
            "\\style(bare,fill:none)\n%s"
            "\\page(p1,width:8in,height:10in){\n%s\n}\n";
        const char *const style = cases[i].style;
        const char *const wanted = cases[i].expected;
        snprintf(text, sizeof(text), layout, style, cases[i].line);
        snprintf(expected, sizeof(expected), layout, style, wanted ? wanted : cases[i].line);
        fixture f = {0};
        litryn_publishing_report r = {0};
        litryn_publishing_view v;
        CHECK(prepare(&f, text));
        CHECK(build_named_files(&f, text, &r) && r.result);
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK &&
              v.graphic_count + v.frame_count == 1);
        char bytes[64];
        litryn_publishing_graphic_plan plan = {0};
        const char *const key = v.frame_count ? "b" : graphic_key(&v, 0);
        const litryn_result got =
            cases[i].box
                ? litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, key,
                                             cases[i].box - 1, "none", bytes, sizeof(bytes), &plan,
                                             false)
                : litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1,
                                                  key, "none", bytes, sizeof(bytes), plan.edits);
        const litryn_source_edit edit = plan.edits[0];
        const bool edits = edit.insert_length || edit.delete_length;
        if (got != LITRYN_OK || edits != (wanted != NULL))
        {
            fprintf(stderr, "fill none %zu: %d, %s\n", i, (int)got, edits ? "an edit" : "none");
        }
        CHECK(got == LITRYN_OK && edits == (wanted != NULL));
        CHECK(!edits || apply_edit(&f, &edit, 1, expected));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS fill none plans: a shape's own fill goes, and a style's is covered by none");
    return true;
}

/* An option added and taken out again leaves the bytes it was added to, however the call is
 * written: a shape's fill by its own command, and a box's stroke, readable and compact. */
static bool options_give_back(void)
{
    static const char *const calls[] = {
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:black)",
        "\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, fill: black )",
        "\\rectangle(\n  x: 1in, y: 1in, width: 1in, height: 1in, fill: black\n)",
        "\\rectangle(\r\n\tx: 1in,\r\n\ty: 1in,\r\n\twidth: 1in,\r\n\theight: 1in, fill: black)",
        "\\rectangle(x: 1in,\n  y: 1in, width: 1in, height: 1in, fill: black)",
        "\\rectangle(x:1in,y:1in,width:1in,height:1in)",
        "\\rectangle( x: 1in, y: 1in, width: 1in, height: 1in )",
        "\\ellipse(\n    x: 72pt, y: 72pt, width: 216pt, height: 144pt\n  )",
        "\\path{\\to(x:1in,y:1in)}",
        "\\path(x: 1in){\\to(x:1in,y:1in)}",
        "\\o",
        "\\o(x: 1in)"};
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
    {
        /* The filled rectangles: write and clear a stroke. */
        const bool stroke = strstr(calls[i], "black") != NULL;
        for (unsigned compact = 0; compact < (stroke ? 2u : 1u); ++compact)
        {
            char text[512], now[600];
            snprintf(text, sizeof(text),
                     "\\let(rust:(r:180,g:80,b:40),o:\\ellipse(width:1in,height:1in))\n"
                     "\\page(p1,width:8in,height:10in){\n%s\n}\n",
                     calls[i]);
            snprintf(now, sizeof(now), "%s", text);
            for (unsigned step = 0; step < 2; ++step)
            {
                fixture f = {0};
                litryn_publishing_report r = {0};
                litryn_publishing_view v;
                CHECK(prepare(&f, now));
                CHECK(build_named_files(&f, now, &r) && r.result);
                CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 1);
                char bytes[64];
                litryn_publishing_graphic_plan plan = {0};
                const char *const key = graphic_key(&v, 0), *const value =
                                                                step ? (stroke ? "" : "none")
                                                                     : "rust";
                const litryn_result got =
                    stroke ? litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91},
                                                        1, key, 1, value, bytes, sizeof(bytes),
                                                        &plan, compact != 0)
                           : litryn_publishing_graphic_paint(r.result, f.source,
                                                             (litryn_source_id){91}, 1, key, value,
                                                             bytes, sizeof(bytes), plan.edits);
                const litryn_source_edit edit = plan.edits[0];
                CHECK(got == LITRYN_OK && (edit.insert_length || edit.delete_length));
                char next[600];
                const size_t length = strlen(now), tail = edit.start + edit.delete_length;
                CHECK(tail <= length && length + edit.insert_length < sizeof(next));
                memcpy(next, now, edit.start);
                if (edit.insert_length)
                {
                    memcpy(next + edit.start, edit.insert, edit.insert_length);
                }
                memcpy(next + edit.start + edit.insert_length, now + tail, length - tail + 1);
                memcpy(now, next, strlen(next) + 1);
                litryn_publishing_report_destroy(&r);
                destroy(&f);
            }
            if (strcmp(now, text))
            {
                fprintf(stderr, "option given back %zu, compact %u:\n%s", i, compact, now);
            }
            CHECK(!strcmp(now, text));
        }
    }
    puts("PASS an option added and taken out leaves the source byte for byte as it was");
    return true;
}

/* A shape's stroke, one part at a time (LANGUAGE §5): merged into what is written, a default
 * removing its part, a bare paint wrapped and a lone paint unwrapped; names and parts a shape
 * cannot draw refuse. */
static bool graphic_line_plans(void)
{
    const char text[] =
        "\\let(rust:(r:180,g:80,b:40),side:2pt,fine-rule:(width:0.25pt),"
        "ring:\\ellipse(width:1in,height:1in))\n"
        "\\page(p1,width:8in,height:10in){\n"
        "\\line(x:1in,y:1in,to:(x:1in,y:1in))\n"
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:rust)\n"
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:rust,width:2pt))\n"
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(width:2pt))\n"
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:fine-rule)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:(paint:rust,cap:round))\n"
        "\\path(stroke:black){\\to(x:1in,y:1in)}\n"
        "\\path(fill:rust,stroke:black){\\to(x:1in,y:0in)\\to(x:0in,y:1in)\\close}\n"
        "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(width:side))\n"
        "\\path{\\to(x:1in,y:1in)}\n"
        "\\ring\n"
        "\\union{\\ring \\ring(x:1in)}\n"
        "}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 13);
    char keys[13][24]; /* Each `#N`. */
    for (size_t i = 0; i < 13; ++i)
    {
        snprintf(keys[i], sizeof(keys[i]), "%s", graphic_key(&v, i));
    }
    char bytes[160] = "untouched";
    litryn_publishing_graphic_plan plan = {0};

    /* Refusals: a line's name and a part reading a value are relationships; a shape with no
     * stroke, a part a shape does not take, an end or alignment its outline cannot draw, a bad
     * width or word and a part out of range are invalid. Each leaves the bytes alone. */
    static const struct
    {
        size_t graphic;
        unsigned part;
        const char *value;
        litryn_result status;
    } refused[] = {{4, 1, "2", LITRYN_ERROR_RELATIONSHIP},
                   {9, 1, "3", LITRYN_ERROR_RELATIONSHIP},
                   {5, 1, "2", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 5, "inside", LITRYN_ERROR_INVALID_ARGUMENT},
                   {6, 6, "arrow", LITRYN_ERROR_INVALID_ARGUMENT},
                   {7, 5, "inside", LITRYN_ERROR_INVALID_ARGUMENT},
                   {8, 7, "arrow", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 1, "0", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 1, "1.23456", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 1, "1pt", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 2, "wavy", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 3, "flat", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 0, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {0, 8, "1", LITRYN_ERROR_INVALID_ARGUMENT}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(litryn_publishing_graphic_line(r.result, f.source, (litryn_source_id){91}, 1,
                                             keys[refused[i].graphic], refused[i].part,
                                             refused[i].value, bytes, sizeof(bytes), &plan,
                                             false) == refused[i].status &&
              !strcmp(bytes, "untouched"));
    }
    /* Already so: written equal, or a default not written. */
    CHECK(litryn_publishing_graphic_line(r.result, f.source, (litryn_source_id){91}, 1, keys[2], 1,
                                         "2", bytes, sizeof(bytes), &plan, false) == LITRYN_OK &&
          !plan.count);
    CHECK(litryn_publishing_graphic_line(r.result, f.source, (litryn_source_id){91}, 1, keys[0], 4,
                                         "miter", bytes, sizeof(bytes), &plan,
                                         false) == LITRYN_OK &&
          !plan.count);

    static const struct
    {
        size_t graphic;
        unsigned part;
        const char *value;
        bool compact;
        const char *line;
    } planned[] = {
        /* A line with none written gains a record, first in its list. */
        {0, 1, "0.5", false, "\\line(stroke:(width:0.5pt),x:1in,y:1in,to:(x:1in,y:1in))\n"},
        {0, 1, "0.5", true, "\\line(stroke:(width:0.5pt),x:1in,y:1in,to:(x:1in,y:1in))\n"},
        /* A shape written with no option list gains one, before its body. */
        {10, 1, "2", false, "\\path(stroke: (width: 2pt)){\\to(x:1in,y:1in)}\n"},
        {11, 2, "dashed", true, "\\ring(stroke:(dash:[3pt,2pt]))\n"},
        {12, 5, "inside", false, "\\union(stroke: (position: inside)){\\ring \\ring(x:1in)}\n"},
        /* A bare paint becomes the record's paint. */
        {1, 2, "dashed", false,
         "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:rust,dash:[3pt,2pt]))\n"},
        /* A record: replaced, added after its last part, or a default removed; a record left with
         * its paint alone becomes that paint. */
        {2, 1, "3", false, "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:rust,width:3pt))\n"},
        {2, 3, "round", false,
         "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:(paint:rust,width:2pt,cap:round))\n"},
        {2, 1, "1", false, "\\line(x:1in,y:1in,to:(x:1in,y:1in),stroke:rust)\n"},
        /* A line's record left empty: the line's own stroke. */
        {3, 1, "1.0", false, "\\line(x:1in,y:1in,to:(x:1in,y:1in))\n"},
        {6, 3, "butt", false, "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:rust)\n"},
        /* An open path's end; a filled closed path aligned outside. */
        {7, 7, "arrow", false, "\\path(stroke:(paint:black,end:arrow)){\\to(x:1in,y:1in)}\n"},
        {8, 5, "outside", false,
         "\\path(fill:rust,stroke:(paint:black,position:outside)){\\to(x:1in,y:0in)\\to(x:0in,y:"
         "1in)\\close}\n"}};

    for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); ++i)
    {
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, text));
        CHECK(build_named_files(&g, text, &built) && built.result);
        CHECK(litryn_publishing_graphic_line(built.result, g.source, (litryn_source_id){91}, 1,
                                             keys[planned[i].graphic], planned[i].part,
                                             planned[i].value, bytes, sizeof(bytes), &plan,
                                             planned[i].compact) == LITRYN_OK &&
              plan.count);
        char expected[2048] = {0};
        const char *line = text;
        for (size_t k = 0; k < 2 + planned[i].graphic; ++k)
        {
            line = strchr(line, '\n') + 1;
        }
        memcpy(expected, text, (size_t)(line - text));
        strcat(expected, planned[i].line);
        strcat(expected, strchr(line, '\n') + 1);
        CHECK(apply_edit(&g, plan.edits, plan.count, expected));
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS graphic line plans: a stroke's parts merged by part, defaults removed, names kept");
    return true;
}

/* A box's own paint and corners, one option at a time (LANGUAGE §5): a frame's fill and stroke
 * paint by name, its stroke width merged into its line, and a frame's or rectangle's corner;
 * `none` and zero remove, unchanged is no edit, and names, values and comments refuse. */
static bool box_edit_plans(void)
{
    const char text[] =
        "\\let(rust:(r:180,g:80,b:40),sky:\\linear-gradient([black,white]),soft:3pt,"
        "fine-rule:(paint:rust,width:0.25pt),tab:(top-left:2pt),rules:(top:black,bottom:rust))\n"
        "\\page(p1,width:8in,height:10in){\n"
        "\\frame(a,x:1in,y:1in,width:2in,height:1in){A}\n"
        "\\frame(b,x:1in,y:1in,width:2in,height:1in,fill:rust,stroke:black){B}\n"
        "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:(width:2pt),corner:soft){C}\n"
        "\\frame(d,x:1in,y:1in,width:2in,height:1in,stroke:fine-rule,corner:(top-left:2pt)){D}\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n"
        "\\ellipse(x:1in,y:1in,width:1in,height:1in,fill:rust)\n"
        "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:(paint:rust,width:2pt)){E}\n"
        "\\frame(x:1in,y:1in,width:2in,height:1in,corner:4pt){F}\n"
        "\\frame(g,x:1in,y:1in,width:2in,height:1in,columns:2,column-rule:(paint:rust,"
        "dash:[2pt,1pt])){G}\n"
        "\\frame(h,x:1in,y:1in,width:2in,height:1in,stroke:rules){H}\n"
        "\\frame(i,x:1in,y:1in,width:2in,height:1in,corner:tab){I}\n"
        "\\frame(j,x:1in,y:1in,width:2in,height:1in,corner:4pt,stroke:(top:black,bottom:(paint:"
        "rust,width:2pt))){J}\n"
        "}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 2);
    char keys[2][24]; /* Each `#N`. */
    for (size_t i = 0; i < 2; ++i)
    {
        snprintf(keys[i], sizeof(keys[i]), "%s", graphic_key(&v, i));
    }
    char bytes[160] = "untouched";
    litryn_publishing_graphic_plan plan = {0};

    /* Refusals: a line's name and a corner reading a value are relationships; an unknown or
     * generated box, a rectangle's paint here, an ellipse's corner, a stroke width on a frame that
     * strokes nothing, an unknown colour, a bad length and a field out of range are invalid. Each
     * leaves the bytes alone. */
    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
        litryn_result status;
    } refused[] = {{"d", 1, "rust", LITRYN_ERROR_RELATIONSHIP},
                   /* Edges and corners named with \\let are edited there. */
                   {"h", 4, "rust", LITRYN_ERROR_RELATIONSHIP},
                   {"h", 9, "2", LITRYN_ERROR_RELATIONSHIP},
                   {"h", 4, "", LITRYN_ERROR_RELATIONSHIP},
                   {"i", 33, "", LITRYN_ERROR_RELATIONSHIP},
                   {"i", 3, "4", LITRYN_ERROR_RELATIONSHIP},
                   {"d", 2, "2", LITRYN_ERROR_RELATIONSHIP},
                   {"c", 3, "4", LITRYN_ERROR_RELATIONSHIP},
                   {"zz", 0, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"@a", 0, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"#0", 0, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"", 1, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 2, "2", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 0, "ochre", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 0, "soft", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 3, "-1", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 3, "1pt", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 3, "1.23456", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 12, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   /* A column rule: none where none is written; a frame's, not a rectangle's. */
                   {"a", 32, "none", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"#0", 32, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 31, "rust", LITRYN_ERROR_INVALID_ARGUMENT}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1, refused[i].box, refused[i].field,
            refused[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != refused[i].status)
        {
            fprintf(stderr, "box %s field %u %s: %d\n", refused[i].box, refused[i].field,
                    refused[i].value, (int)got);
        }
        CHECK(got == refused[i].status && !strcmp(bytes, "untouched"));
    }
    CHECK(litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, keys[1], 3, "2",
                                     bytes, sizeof(bytes), &plan,
                                     false) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, keys[0], 0,
                                     "black", bytes, sizeof(bytes), &plan,
                                     false) == LITRYN_ERROR_INVALID_ARGUMENT &&
          /* A shape's stroke width and an ellipse's edges have the shape's own commands. */
          litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, keys[1], 2, "2",
                                     bytes, sizeof(bytes), &plan,
                                     false) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, keys[1], 4,
                                     "rust", bytes, sizeof(bytes), &plan,
                                     false) == LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, keys[1], 1,
                                     "ochre", bytes, sizeof(bytes), &plan,
                                     false) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !strcmp(bytes, "untouched"));

    /* Taking away a part not written here refuses: nothing here takes it away. */
    static const struct
    {
        const char *box;
        unsigned field;
    } unwritten[] = {{"a", 0}, {"a", 1},  {"a", 2}, {"a", 3}, {"b", 2},
                     {"a", 4}, {"a", 33}, {"j", 5}, {"j", 1}, {"j", 8}};

    for (size_t i = 0; i < sizeof(unwritten) / sizeof(unwritten[0]); ++i)
    {
        CHECK(litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         unwritten[i].box, unwritten[i].field, "", bytes,
                                         sizeof(bytes), &plan,
                                         false) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !strcmp(bytes, "untouched"));
    }

    /* Already so: written equal, or none or square where nothing is written. */
    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
    } same[] = {{"b", 0, "rust"}, {"b", 1, "black"}, {"a", 0, "none"}, {"a", 1, "none"},
                {"a", 3, "0"},    {"e", 2, "2"},     {"e", 1, "rust"}};

    for (size_t i = 0; i < sizeof(same) / sizeof(same[0]); ++i)
    {
        plan.count = 99;
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1, same[i].box, same[i].field,
            same[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != LITRYN_OK || plan.count)
        {
            fprintf(stderr, "same %zu: %d, %zu edits\n", i, (int)got, plan.count);
        }
        CHECK(litryn_publishing_box_edit(r.result, f.source, (litryn_source_id){91}, 1, same[i].box,
                                         same[i].field, same[i].value, bytes, sizeof(bytes), &plan,
                                         false) == LITRYN_OK &&
              !plan.count);
    }

    static const struct
    {
        const char *box;
        size_t line;
        unsigned field;
        const char *value;
        bool compact;
        const char *after;
    } planned[] = {
        /* Added after the subject, readable or compact. */
        {"a", 0, 0, "rust", false, "\\frame(a,fill:rust,x:1in,y:1in,width:2in,height:1in){A}\n"},
        {"a", 0, 0, "sky", true, "\\frame(a,fill:sky,x:1in,y:1in,width:2in,height:1in){A}\n"},
        {"a", 0, 1, "white", false,
         "\\frame(a,stroke:white,x:1in,y:1in,width:2in,height:1in){A}\n"},
        /* A whole stroke may be a gradient (LANGUAGE §5). */
        {"a", 0, 1, "sky", false, "\\frame(a,stroke:sky,x:1in,y:1in,width:2in,height:1in){A}\n"},
        {"a", 0, 3, "4.5", false, "\\frame(a,corner:4.5pt,x:1in,y:1in,width:2in,height:1in){A}\n"},
        /* Replaced in place; `none` written over a paint, standing over what a style gives. */
        {"b", 1, 0, "paper", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,fill:paper,stroke:black){B}\n"},
        {"b", 1, 0, "none", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,fill:none,stroke:black){B}\n"},
        {"b", 1, 1, "none", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,fill:rust,stroke:none){B}\n"},
        /* Empty takes the part written here away, with its comma. */
        {"b", 1, 0, "", false, "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:black){B}\n"},
        {"b", 1, 1, "", false, "\\frame(b,x:1in,y:1in,width:2in,height:1in,fill:rust){B}\n"},
        {"e", 6, 1, "", false,
         "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:(width:2pt)){E}\n"},
        {"e", 6, 2, "", false, "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:rust){E}\n"},
        {"c", 2, 2, "", false, "\\frame(c,x:1in,y:1in,width:2in,height:1in,corner:soft){C}\n"},
        {"c", 2, 3, "", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:(width:2pt)){C}\n"},
        {"d", 3, 1, "", false,
         "\\frame(d,x:1in,y:1in,width:2in,height:1in,corner:(top-left:2pt)){D}\n"},
        {"d", 3, 33, "", false,
         "\\frame(d,x:1in,y:1in,width:2in,height:1in,stroke:fine-rule){D}\n"},
        /* An edge's part, the edge with its last part, the stroke with its last edge; one radius
         * becomes the record of the other three corners. */
        {"j", 11, 10, "", false,
         "\\frame(j,x:1in,y:1in,width:2in,height:1in,corner:4pt,stroke:(top:black,bottom:rust)){J}"
         "\n"},
        {"j", 11, 6, "", false,
         "\\frame(j,x:1in,y:1in,width:2in,height:1in,corner:4pt,stroke:(top:black,bottom:(width:"
         "2pt))){J}\n"},
        {"j", 11, 4, "", false,
         "\\frame(j,x:1in,y:1in,width:2in,height:1in,corner:4pt,stroke:(bottom:(paint:rust,width:"
         "2pt))){J}\n"},
        {"j", 11, 33, "", false,
         "\\frame(j,x:1in,y:1in,width:2in,height:1in,corner:(top-right:4pt,bottom-right:4pt,"
         "bottom-left:4pt),stroke:(top:black,bottom:(paint:rust,width:2pt))){J}\n"},
        /* A record's paint is added first, and its width merged as the shape inspector's. */
        {"c", 2, 1, "rust", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:(paint:rust,width:2pt),"
         "corner:soft){C}\n"},
        {"e", 6, 1, "black", false,
         "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:(paint:black,width:2pt)){E}\n"},
        {"e", 6, 2, "1", false,
         "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:(paint:rust,width:1pt)){E}\n"},
        {"b", 1, 2, "0.5", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,fill:rust,stroke:(paint:black,width:0.5pt)){B}"
         "\n"},
        /* A column rule's paint by name, in place of the line written there; none removes it. */
        {"a", 0, 32, "rust", false,
         "\\frame(a,column-rule:rust,x:1in,y:1in,width:2in,height:1in){A}\n"},
        {"g", 8, 32, "black", false,
         "\\frame(g,x:1in,y:1in,width:2in,height:1in,columns:2,column-rule:black){G}\n"},
        {"g", 8, 32, "none", false, "\\frame(g,x:1in,y:1in,width:2in,height:1in,columns:2){G}\n"},
        /* A column rule and an edge take a gradient's name as every line does (LANGUAGE §5). */
        {"g", 8, 32, "sky", false,
         "\\frame(g,x:1in,y:1in,width:2in,height:1in,columns:2,column-rule:sky){G}\n"},
        {"a", 0, 4, "sky", false,
         "\\frame(a,stroke:(top:sky),x:1in,y:1in,width:2in,height:1in){A}\n"},
        /* One radius replaces a record; zero is written. */
        {"d", 3, 3, "6", false,
         "\\frame(d,x:1in,y:1in,width:2in,height:1in,stroke:fine-rule,corner:6pt){D}\n"},
        {"d", 3, 3, "0", false,
         "\\frame(d,x:1in,y:1in,width:2in,height:1in,stroke:fine-rule,corner:0pt){D}\n"},
        /* A rectangle's corner, by its #N. */
        {"#", 4, 3, "2", false,
         "\\rectangle(corner:2pt,x:1in,y:1in,width:1in,height:1in,fill:rust)\n"},
        /* A rectangle's and an ellipse's whole stroke, by its #N: a colour or a gradient. */
        {"#", 4, 1, "rust", false,
         "\\rectangle(stroke:rust,x:1in,y:1in,width:1in,height:1in,fill:rust)\n"},
        {"#1", 5, 1, "sky", true,
         "\\ellipse(stroke:sky,x:1in,y:1in,width:1in,height:1in,fill:rust)\n"}};

    for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); ++i)
    {
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, text));
        CHECK(build_named_files(&g, text, &built) && built.result);
        const char *box =
            planned[i].box[0] == '#' ? keys[planned[i].box[1] == '1'] : planned[i].box;
        const litryn_result got = litryn_publishing_box_edit(
            built.result, g.source, (litryn_source_id){91}, 1, box, planned[i].field,
            planned[i].value, bytes, sizeof(bytes), &plan, planned[i].compact);
        if (got != LITRYN_OK || !plan.count)
        {
            fprintf(stderr, "planned %zu: %d, %zu edits\n", i, (int)got, plan.count);
        }
        CHECK(got == LITRYN_OK && plan.count);
        char expected[2048] = {0};
        const char *line = text;
        for (size_t k = 0; k < 2 + planned[i].line; ++k)
        {
            line = strchr(line, '\n') + 1;
        }
        memcpy(expected, text, (size_t)(line - text));
        strcat(expected, planned[i].after);
        strcat(expected, strchr(line, '\n') + 1);
        CHECK(apply_edit(&g, plan.edits, plan.count, expected));
        /* The edited source builds. */
        fixture h = {0};
        litryn_publishing_report again = {0};
        CHECK(prepare(&h, expected));
        CHECK(build_named_files(&h, expected, &again) && again.result);
        litryn_publishing_report_destroy(&again);
        destroy(&h);
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    /* A comment inside what changes refuses. */
    {
        const char commented[] = "\\page(p1,width:8in,height:10in){\n"
                                 "\\frame(a,x:1in,y:1in,width:2in,height:1in,fill:(r:1,-- c\n"
                                 "g:2,b:3)){A}\n"
                                 "}\n";
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, commented));
        CHECK(build_named_files(&g, commented, &built) && built.result);
        strcpy(bytes, "untouched");
        CHECK(litryn_publishing_box_edit(built.result, g.source, (litryn_source_id){91}, 1, "a", 0,
                                         "white", bytes, sizeof(bytes), &plan,
                                         false) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !strcmp(bytes, "untouched"));
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    /* A stroke's line of any length (past the 200 bytes once fixed) becomes the record of its
     * four edges, the changed one with its paint replaced. */
    {
        char dash[400] = {0};
        for (size_t k = 0; k < 60; ++k)
        {
            strcat(dash, k ? ",1pt" : "1pt");
        }
        char line[512], changed[512], source[1024], expected[2304], edited[2112];
        snprintf(line, sizeof line, "(paint:rust,width:2pt,dash:[%s])", dash);
        snprintf(changed, sizeof changed, "(paint:black,width:2pt,dash:[%s])", dash);
        CHECK(strlen(line) > 200);
        snprintf(source, sizeof source,
                 "\\let(rust:(r:180,g:80,b:40))\n\\page(p1,width:8in,height:10in){\n"
                 "\\frame(a,x:1in,y:1in,width:2in,height:1in,stroke:%s){A}\n}\n",
                 line);
        snprintf(edited, sizeof edited, "stroke:(top:%s,right:%s,bottom:%s,left:%s)", changed, line,
                 line, line);
        snprintf(expected, sizeof expected,
                 "\\let(rust:(r:180,g:80,b:40))\n\\page(p1,width:8in,height:10in){\n"
                 "\\frame(a,x:1in,y:1in,width:2in,height:1in,%s){A}\n}\n",
                 edited);
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, source));
        CHECK(build_named_files(&g, source, &built) && built.result);
        char room[4096];
        CHECK(litryn_publishing_box_edit(built.result, g.source, (litryn_source_id){91}, 1, "a", 4,
                                         "black", room, sizeof(room), &plan, false) == LITRYN_OK &&
              plan.count);
        CHECK(apply_edit(&g, plan.edits, plan.count, expected));
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS box edit plans: a frame's fill, stroke and corner, a rectangle's corner, by option");
    return true;
}

/* A style's paragraph box (LANGUAGE §6, box_edit fields 16 on): its fill, stroke, corner and
 * edges as a frame's are written, and its inset (one length, zero removing it) and box-width
 * (`column` removing it, `text`, or a length); a frame has neither, and a style's box needs a
 * declared style. */
static bool style_box_plans(void)
{
    const char text[] =
        "\\let(rust:(r:180,g:80,b:40),soft:3pt)\n"
        "\\style(plain,font-size:9pt)\n"
        "\\style(boxed,fill:rust,inset:soft,box-width:2in)\n"
        "\\page(p1,width:8in,height:10in){\\frame(a,x:1in,y:1in,width:2in,"
        "height:1in){A}}\n"
        "\\style(ruled, stroke: (top: (paint: rust, width: 1.5pt)), inset: (top: 2mm))\n";

    static const struct
    {
        size_t line;
        unsigned field;
        const char *value;
        const char *after;
    } planned[] = {
        {1, 16, "rust", "\\style(plain,fill:rust,font-size:9pt)\n"},
        {1, 20, "black", "\\style(plain,stroke:(top:black),font-size:9pt)\n"},
        {1, 28, "4.5", "\\style(plain,inset:4.5pt,font-size:9pt)\n"},
        {1, 29, "text", "\\style(plain,box-width:text,font-size:9pt)\n"},
        /* `none` and `column` written as typed; empty takes the style's own option away. */
        {2, 16, "none", "\\style(boxed,fill:none,inset:soft,box-width:2in)\n"},
        {2, 16, "", "\\style(boxed,inset:soft,box-width:2in)\n"},
        {2, 29, "column", "\\style(boxed,fill:rust,inset:soft,box-width:column)\n"},
        {2, 29, "", "\\style(boxed,fill:rust,inset:soft)\n"},
        {2, 28, "", "\\style(boxed,fill:rust,box-width:2in)\n"},
        {2, 29, "36", "\\style(boxed,fill:rust,inset:soft,box-width:36pt)\n"},
        {2, 19, "2", "\\style(boxed,corner:2pt,fill:rust,inset:soft,box-width:2in)\n"},
        /* A rule below added after the rule above, then its width merged into it. */
        {4, 22, "rust",
         "\\style(ruled, stroke: (top: (paint: rust, width: 1.5pt), bottom: rust), inset: (top: "
         "2mm))\n"},
        {4, 28, "6", "\\style(ruled, stroke: (top: (paint: rust, width: 1.5pt)), inset: 6pt)\n"},
        /* The rule above's width, in its line's record, the default too; taken away (Reset), it
         * leaves the paint. */
        {4, 24, "2",
         "\\style(ruled, stroke: (top: (paint: rust, width: 2pt)), inset: (top: 2mm))\n"},
        {4, 24, "1",
         "\\style(ruled, stroke: (top: (paint: rust, width: 1pt)), inset: (top: 2mm))\n"},
        {4, 24, "", "\\style(ruled, stroke: (top: rust), inset: (top: 2mm))\n"},
    };

    for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); ++i)
    {
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, text));
        CHECK(build_named_files(&g, text, &built) && built.result);
        char bytes[512];
        litryn_publishing_graphic_plan plan = {0};
        const litryn_result got = litryn_publishing_box_edit(
            built.result, g.source, (litryn_source_id){91}, 1,
            planned[i].line == 1   ? "plain"
            : planned[i].line == 2 ? "boxed"
                                   : "ruled",
            planned[i].field, planned[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != LITRYN_OK || !plan.count)
            fprintf(stderr, "style box %zu: %d, %zu edits\n", i, (int)got, plan.count);
        CHECK(got == LITRYN_OK && plan.count);
        char expected[1024] = {0};
        const char *line = text;
        for (size_t k = 0; k < planned[i].line; ++k)
            line = strchr(line, '\n') + 1;
        memcpy(expected, text, (size_t)(line - text));
        strcat(expected, planned[i].after);
        strcat(expected, strchr(line, '\n') + 1);
        CHECK(apply_edit(&g, plan.edits, plan.count, expected));
        fixture h = {0};
        litryn_publishing_report again = {0};
        CHECK(prepare(&h, expected));
        CHECK(build_named_files(&h, expected, &again) && again.result);
        litryn_publishing_report_destroy(&again);
        destroy(&h);
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);

    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
        litryn_result status;
    } refused[] = {
        /* An inset reading a shared value is the relationship's. */
        {"boxed", 28, "2", LITRYN_ERROR_RELATIONSHIP},
        {"boxed", 29, "0", LITRYN_ERROR_INVALID_ARGUMENT},
        {"boxed", 29, "wide", LITRYN_ERROR_INVALID_ARGUMENT},
        {"boxed", 28, "-1", LITRYN_ERROR_INVALID_ARGUMENT},
        {"missing", 16, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
        /* A frame has no inset or box-width of a paragraph box; no fields between. */
        {"a", 12, "2", LITRYN_ERROR_INVALID_ARGUMENT},
        {"plain", 14, "2", LITRYN_ERROR_INVALID_ARGUMENT},
        {"plain", 30, "2", LITRYN_ERROR_INVALID_ARGUMENT},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char bytes[64] = "untouched";
        litryn_publishing_graphic_plan plan = {0};
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1, refused[i].box, refused[i].field,
            refused[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != refused[i].status)
            fprintf(stderr, "style box refused %zu: %d\n", i, (int)got);
        CHECK(got == refused[i].status && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS style box plans: a style's fill, edges, corner, inset and box-width, by option");
    return true;
}

/* A box's stroke edge by edge (LANGUAGE §12, box_edit fields 4 to 11): an edge record's edge
 * changed, added or removed; a stroke of one line written out as its four edges with one changed;
 * nothing stroked gaining one edge, on square or rounded corners, and a corner beside edges. Names,
 * values and the whole-stroke options of an edge record refuse. */
/* A box's corners one at a time (litryn_publishing_box_edit, fields 33 + k, a style's 37 + k), and
 * a frame's or a rectangle's paint taken from its object style: a change written as the
 * object's own option, the style's value with that change, the style untouched. */
static bool corner_and_styled_plans(void)
{
    const char text[] = "\\let(rust:(r:180,g:80,b:40),r:3pt,leaf:(top-left:4pt))\n"
                        "\\style(boxed,fill:rust,stroke:(paint:rust,width:2pt),corner:4pt)\n"
                        "\\style(edged,stroke:(top:rust,bottom:(paint:rust,width:2pt)),\n"
                        "  corner:(top-left:2mm))\n"
                        "\\page(p1,width:8in,height:10in){\n"
                        "\\frame(a,x:1in,y:1in,width:2in,height:1in){A}\n"
                        "\\frame(b,x:1in,y:1in,width:2in,height:1in,corner:3mm){B}\n"
                        "\\frame(c,x:1in,y:1in,width:2in,height:1in,corner:(top-left:2pt,"
                        "bottom-right:5pt)){C}\n"
                        "\\frame(d,x:1in,y:1in,width:2in,height:1in,corner:leaf){D}\n"
                        "\\frame(e,x:1in,y:1in,width:2in,height:1in,corner:(top-right:r)){E}\n"
                        "\\frame(f,x:1in,y:1in,width:2in,height:1in,corner:(top-left:2pt)){F}\n"
                        "\\frame(s,x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"
                        "\\frame(t,x:1in,y:1in,width:2in,height:1in,style:edged){T}\n"
                        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,corner:4pt)\n"
                        "\\frame(u, x:1in, y:1in, width:2in, height:1in, style:boxed){U}\n"
                        "\\frame(w,x:1in,y:1in,width:2in,height:1in,style:boxed,stroke:(width:3pt),"
                        "corner:(top-left:1pt)){W}\n"
                        "\\frame(x,x:1in,y:1in,width:2in,height:1in,style:edged,stroke:(bottom:"
                        "(width:3pt),left:black)){X}\n"
                        "}\n";

    enum
    {
        HEAD = 5 /* Lines before the page's first child. */
    };

    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 1);
    char key[24]; /* `#N`. */
    snprintf(key, sizeof(key), "%s", graphic_key(&v, 0));
    /* Each part a frame takes from its style, for an editor to show as the style's: what the
     * frame's own options leave out, part by part, its own record merging with the style's. */
    {
        enum
        {
            FILL = LITRYN_PUBLISHING_STYLED_PART_FILL,
            PAINT = LITRYN_PUBLISHING_STYLED_PART_PAINT,
            WIDTH = LITRYN_PUBLISHING_STYLED_PART_WIDTH,
            EDGE_PAINT = LITRYN_PUBLISHING_STYLED_PART_EDGE_PAINT,
            EDGE_WIDTH = LITRYN_PUBLISHING_STYLED_PART_EDGE_WIDTH,
            CORNER = LITRYN_PUBLISHING_STYLED_PART_CORNER
        };

        static const struct
        {
            const char *frame;
            unsigned parts;
        } styled[] = {
            {"a", 0},
            {"b", 0},
            /* Its style's fill, stroke and corner. */
            {"s", FILL | PAINT | WIDTH | CORNER * 15},
            /* Its own width and top-left corner over the style's paint and one radius. */
            {"w", FILL | PAINT | CORNER * 14},
            /* Its style's edges and corner. */
            {"t", EDGE_PAINT * 5 | EDGE_WIDTH * 5 | CORNER * 15},
            /* Its own bottom width and left edge over the style's top and bottom paint. */
            {"x", EDGE_PAINT * 5 | EDGE_WIDTH | CORNER * 15},
        };

        for (size_t i = 0; i < sizeof(styled) / sizeof(styled[0]); ++i)
        {
            const litryn_publishing_frame *frame = NULL;
            for (size_t k = 0; k < v.frame_count; ++k)
            {
                frame = !strcmp(litryn_publishing_frame_at(v.order, k).id, styled[i].frame)
                            ? litryn_publishing_frame_at(v.order, k).definition
                            : frame;
            }
            const unsigned parts =
                frame && frame->paint_box ? v.frame_paints[frame->paint_box - 1].styled_parts : 0;
            if (!frame || parts != styled[i].parts)
            {
                fprintf(stderr, "styled parts of %s: %#x\n", styled[i].frame, parts);
            }
            CHECK(frame && parts == styled[i].parts);
        }
    }
    char bytes[1024] = "untouched";
    litryn_publishing_graphic_plan plan = {0};

    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
        litryn_result status;
    } refused[] = {/* Points as a width is written, a corner field in range. */
                   {"a", 33, "6pt", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 41, "6", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"boxed", 33, "6", LITRYN_ERROR_INVALID_ARGUMENT},
                   /* A named record, or a corner reading a value, is the relationship's. */
                   {"d", 33, "6", LITRYN_ERROR_RELATIONSHIP},
                   {"e", 34, "6", LITRYN_ERROR_RELATIONSHIP}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1, refused[i].box, refused[i].field,
            refused[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != refused[i].status)
        {
            fprintf(stderr, "corner %s field %u %s: %d\n", refused[i].box, refused[i].field,
                    refused[i].value, (int)got);
        }
        CHECK(got == refused[i].status && !strcmp(bytes, "untouched"));
    }

    /* Already so: a corner not written set square, one written so, a style's value as it is. */
    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
    } same[] = {{"a", 33, "0"}, {"c", 33, "2"},   {"c", 34, "0"},  {"s", 3, "4"},
                {"s", 35, "4"}, {"s", 0, "rust"}, {"t", 5, "none"}};

    for (size_t i = 0; i < sizeof(same) / sizeof(same[0]); ++i)
    {
        plan.count = 99;
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1, same[i].box, same[i].field,
            same[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != LITRYN_OK || plan.count)
        {
            fprintf(stderr, "corner same %zu: %d, %zu edits\n", i, (int)got, plan.count);
        }
        CHECK(got == LITRYN_OK && !plan.count);
    }

    static const struct
    {
        const char *box;
        size_t line; /* The line it changes, counted from the page's first child; SIZE_MAX the
                        style boxed's. */
        unsigned field;
        const char *value;
        bool compact;
        const char *after;
    } planned[] = {
        /* None written: a record of that corner. */
        {"a", 0, 33, "6", false,
         "\\frame(a,corner:(top-left:6pt),x:1in,y:1in,width:2in,height:1in){A}\n"},
        {"a", 0, 35, "1.5", true,
         "\\frame(a,corner:(bottom-right:1.5pt),x:1in,y:1in,width:2in,height:1in){A}\n"},
        /* One length: the record of four, the others as written. */
        {"b", 1, 34, "6", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,corner:(top-left:3mm,top-right:6pt,bottom-"
         "right:3mm,bottom-left:3mm)){B}\n"},
        {"b", 1, 33, "0", true,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,corner:(top-left:0pt,top-right:3mm,"
         "bottom-right:3mm,bottom-left:3mm)){B}\n"},
        {"b", 1, 33, "", true,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,corner:(top-right:3mm,bottom-right:3mm,"
         "bottom-left:3mm)){B}\n"},
        /* A record: a corner replaced, added after the last, taken away; with the last, the
         * option. */
        {"c", 2, 33, "6", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,corner:(top-left:6pt,bottom-right:5pt)){C}\n"},
        {"c", 2, 34, "1", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,corner:(top-left:2pt,bottom-right:5pt,top-"
         "right:1pt)){C}\n"},
        {"c", 2, 33, "0", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,corner:(top-left:0pt,bottom-right:5pt)){C}\n"},
        {"c", 2, 33, "", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,corner:(bottom-right:5pt)){C}\n"},
        {"e", 4, 33, "2", true,
         "\\frame(e,x:1in,y:1in,width:2in,height:1in,corner:(top-right:r,top-left:2pt)){E}\n"},
        {"f", 5, 33, "", false, "\\frame(f,x:1in,y:1in,width:2in,height:1in){F}\n"},
        /* What the frame takes from its style: its own option, the part changed alone, which
         * merges by name with the style's. */
        {"s", 6, 2, "3", false,
         "\\frame(s,stroke:(width:3pt),x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"},
        {"s", 6, 1, "black", true,
         "\\frame(s,stroke:black,x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"},
        {"s", 6, 1, "none", false,
         "\\frame(s,stroke:none,x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"},
        {"s", 6, 0, "none", false,
         "\\frame(s,fill:none,x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"},
        {"s", 6, 3, "0", false,
         "\\frame(s,corner:0pt,x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"},
        {"s", 6, 34, "6", false,
         "\\frame(s,corner:(top-right:6pt),x:1in,y:1in,width:2in,height:1in,style:boxed){S}\n"},
        {"t", 7, 8, "3", false,
         "\\frame(t,stroke:(top:(width:3pt)),x:1in,y:1in,width:2in,height:1in,style:edged){T}\n"},
        {"t", 7, 4, "none", true,
         "\\frame(t,stroke:(top:none),x:1in,y:1in,width:2in,height:1in,style:edged){T}\n"},
        {"t", 7, 33, "0", false,
         "\\frame(t,corner:(top-left:0pt),x:1in,y:1in,width:2in,height:1in,style:edged){T}\n"},
        /* A rectangle by its #N, and a style's box by its name. */
        {"#", 8, 35, "2", false,
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,corner:(top-left:4pt,top-right:"
         "4pt,bottom-right:2pt,bottom-left:4pt))\n"},
        /* A spaced call keeps its spacing on both sides of the new option. */
        {"u", 9, 2, "3", false,
         "\\frame(u, stroke: (width: 3pt), x:1in, y:1in, width:2in, height:1in, style:boxed){U}\n"},
        {"boxed", SIZE_MAX, 38, "6", true,
         "\\style(boxed,fill:rust,stroke:(paint:rust,width:2pt),corner:(top-left:4pt,"
         "top-right:6pt,bottom-right:4pt,bottom-left:4pt))\n"}};

    for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); ++i)
    {
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, text));
        CHECK(build_named_files(&g, text, &built) && built.result);
        const litryn_result got = litryn_publishing_box_edit(
            built.result, g.source, (litryn_source_id){91}, 1,
            planned[i].box[0] == '#' ? key : planned[i].box, planned[i].field, planned[i].value,
            bytes, sizeof(bytes), &plan, planned[i].compact);
        if (got != LITRYN_OK || !plan.count)
        {
            fprintf(stderr, "corner planned %zu: %d, %zu edits\n", i, (int)got, plan.count);
        }
        CHECK(got == LITRYN_OK && plan.count);
        char expected[4096] = {0};
        const char *line = text;
        const size_t skip = planned[i].line == SIZE_MAX ? 1 : HEAD + planned[i].line;
        for (size_t k = 0; k < skip; ++k)
        {
            line = strchr(line, '\n') + 1;
        }
        memcpy(expected, text, (size_t)(line - text));
        strcat(expected, planned[i].after);
        strcat(expected, strchr(line, '\n') + 1);
        if (!apply_edit(&g, plan.edits, plan.count, expected))
        {
            fprintf(stderr, "corner planned %zu differs\n", i);
            return false;
        }
        fixture h = {0};
        litryn_publishing_report again = {0};
        CHECK(prepare(&h, expected));
        CHECK(build_named_files(&h, expected, &again) && again.result);
        litryn_publishing_report_destroy(&again);
        destroy(&h);
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    /* A comment in the record refuses. */
    {
        const char commented[] =
            "\\page(p1,width:8in,height:10in){\n"
            "\\frame(a,x:1in,y:1in,width:2in,height:1in,corner:(top-left:2pt,-- c\n"
            "bottom-right:2pt)){A}\n"
            "}\n";
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, commented));
        CHECK(build_named_files(&g, commented, &built) && built.result);
        strcpy(bytes, "untouched");
        CHECK(litryn_publishing_box_edit(built.result, g.source, (litryn_source_id){91}, 1, "a", 34,
                                         "3", bytes, sizeof(bytes), &plan,
                                         false) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !strcmp(bytes, "untouched"));
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS corner and styled plans: a corner at a time; a style's paint changed as the "
         "object's own");
    return true;
}

static bool edge_edit_plans(void)
{
    const char text[] =
        "\\let(rust:(r:180,g:80,b:40),fine-rule:(paint:rust,width:0.25pt),w:2pt)\n"
        "\\page(p1,width:8in,height:10in){\n"
        "\\frame(a,x:1in,y:1in,width:2in,height:1in){A}\n"
        "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,bottom:(paint:rust,"
        "width:2pt))){B}\n"
        "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:rust){C}\n"
        "\\frame(d,x:1in,y:1in,width:2in,height:1in,stroke:(paint:rust,width:w,dash:[1pt])){D}\n"
        "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:rust,corner:2pt){E}\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,stroke:(left:fine-rule))\n"
        "\\frame(g,x:1in,y:1in,width:2in,height:1in,stroke:(top:(width:2pt))){G}\n"
        "\\frame(h,x:1in,y:1in,width:2in,height:1in,stroke:fine-rule){H}\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:(left:rust))\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:rust)\n"
        "\\ellipse(x:1in,y:1in,width:1in,height:1in)\n"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,stroke:rust)\n"
        "}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.graphic_count == 6);
    char keys[6][24]; /* Each shape's `#N`, the first named `#` below and the others `1` to `5`. */
    for (size_t i = 0; i < 6; ++i)
    {
        snprintf(keys[i], sizeof(keys[i]), "%s", graphic_key(&v, i));
    }
    const char *const key = keys[0];
    char bytes[512] = "untouched";
    litryn_publishing_graphic_plan plan = {0};

    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
        litryn_result status;
    } refused[] = {/* An edge record is edited by edge. */
                   {"b", 1, "rust", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"b", 2, "2", LITRYN_ERROR_INVALID_ARGUMENT},
                   /* A paint is a colour or none; a width a number of points. */
                   {"a", 4, "ochre", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 4, "w", LITRYN_ERROR_INVALID_ARGUMENT},
                   {"a", 8, "2pt", LITRYN_ERROR_INVALID_ARGUMENT},
                   /* A line's name and a part reading a value are relationships. */
                   {"#", 7, "black", LITRYN_ERROR_RELATIONSHIP},
                   {"#", 11, "2", LITRYN_ERROR_RELATIONSHIP},
                   {"h", 4, "black", LITRYN_ERROR_RELATIONSHIP},
                   {"d", 8, "3", LITRYN_ERROR_RELATIONSHIP}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1,
            refused[i].box[0] == '#' ? key : refused[i].box, refused[i].field, refused[i].value,
            bytes, sizeof(bytes), &plan, false);
        if (got != refused[i].status)
        {
            fprintf(stderr, "edge %s field %u %s: %d\n", refused[i].box, refused[i].field,
                    refused[i].value, (int)got);
        }
        CHECK(got == refused[i].status && !strcmp(bytes, "untouched"));
    }
    /* A shape inspector's stroke parts refuse a stroke by edge. */
    CHECK(litryn_publishing_graphic_line(r.result, f.source, (litryn_source_id){91}, 1, key, 1, "2",
                                         bytes, sizeof(bytes), &plan,
                                         false) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !strcmp(bytes, "untouched"));

    /* Already so. */
    static const struct
    {
        const char *box;
        unsigned field;
        const char *value;
    } same[] = {{"b", 4, "black"},
                {"b", 5, "none"},
                {"a", 4, "none"},
                {"c", 8, "1"},
                {"c", 4, "rust"},
                {"b", 10, "2"},
                /* A shape's default outline is the 1pt black line. */
                {"1", 4, "black"},
                {"1", 9, "1"}};

    for (size_t i = 0; i < sizeof(same) / sizeof(same[0]); ++i)
    {
        plan.count = 99;
        const litryn_result got = litryn_publishing_box_edit(
            r.result, f.source, (litryn_source_id){91}, 1,
            same[i].box[0] < 'a' ? keys[same[i].box[0] - '0'] : same[i].box, same[i].field,
            same[i].value, bytes, sizeof(bytes), &plan, false);
        if (got != LITRYN_OK || plan.count)
        {
            fprintf(stderr, "edge same %zu: %d, %zu edits\n", i, (int)got, plan.count);
        }
        CHECK(got == LITRYN_OK && !plan.count);
    }

    static const struct
    {
        const char *box;
        size_t line;
        unsigned field;
        const char *value;
        bool compact;
        const char *after;
    } planned[] = {
        /* Nothing stroked: the edge alone. */
        {"a", 0, 4, "rust", false,
         "\\frame(a,stroke:(top:rust),x:1in,y:1in,width:2in,height:1in){A}\n"},
        {"a", 0, 6, "black", true,
         "\\frame(a,stroke:(bottom:black),x:1in,y:1in,width:2in,height:1in){A}\n"},
        /* An edge record: an edge added after the others, written `none`, taken away, or its line
         * changed. */
        {"b", 1, 5, "rust", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,bottom:(paint:rust,width:"
         "2pt),right:rust)){B}\n"},
        {"b", 1, 4, "none", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:none,bottom:(paint:rust,"
         "width:2pt))){B}\n"},
        {"b", 1, 4, "", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(bottom:(paint:rust,width:2pt))){B}\n"},
        {"b", 1, 9, "2", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,bottom:(paint:rust,width:"
         "2pt),right:(width:2pt))){B}\n"},
        {"b", 1, 6, "black", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,bottom:(paint:black,"
         "width:2pt))){B}\n"},
        {"b", 1, 10, "3", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,bottom:(paint:rust,"
         "width:3pt))){B}\n"},
        {"b", 1, 8, "2", false,
         "\\frame(b,x:1in,y:1in,width:2in,height:1in,stroke:(top:(paint:black,width:2pt),bottom:("
         "paint:rust,width:2pt))){B}\n"},
        /* An edge whose record writes no paint is black: its paint written, or its width. */
        {"g", 6, 4, "black", false,
         "\\frame(g,x:1in,y:1in,width:2in,height:1in,stroke:(top:(paint:black,width:2pt))){G}\n"},
        {"g", 6, 8, "3", false,
         "\\frame(g,x:1in,y:1in,width:2in,height:1in,stroke:(top:(width:3pt))){G}\n"},
        /* One line becomes its four edges, the chosen one changed or written `none`. */
        {"c", 2, 6, "black", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:(top:rust,right:rust,bottom:black,left:"
         "rust)){C}\n"},
        {"c", 2, 7, "none", false,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:(top:rust,right:rust,bottom:rust,left:"
         "none)){C}\n"},
        {"c", 2, 8, "2", true,
         "\\frame(c,x:1in,y:1in,width:2in,height:1in,stroke:(top:(paint:rust,width:2pt),"
         "right:rust,bottom:rust,left:rust)){C}\n"},
        {"d", 3, 4, "black", false,
         "\\frame(d,x:1in,y:1in,width:2in,height:1in,stroke:(top:(paint:black,width:w,dash:[1pt]),"
         "right:(paint:rust,width:w,dash:[1pt]),bottom:(paint:rust,width:w,dash:[1pt]),left:(paint:"
         "rust,width:w,dash:[1pt]))){D}\n"},
        /* A rounded box's line written out by edge, its corner kept; an edge record rounded. */
        {"e", 4, 4, "black", false,
         "\\frame(e,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,right:rust,bottom:rust,left:"
         "rust),corner:2pt){E}\n"},
        {"b", 1, 3, "2", false,
         "\\frame(b,corner:2pt,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,bottom:(paint:"
         "rust,width:2pt))){B}\n"},
        {"h", 7, 5, "none", false,
         "\\frame(h,x:1in,y:1in,width:2in,height:1in,stroke:(top:fine-rule,right:none,bottom:fine-"
         "rule,left:fine-rule)){H}\n"},
        /* Nothing stroked: an edge's width alone, its paint the default. */
        {"a", 0, 8, "2", false,
         "\\frame(a,stroke:(top:(width:2pt)),x:1in,y:1in,width:2in,height:1in){A}\n"},
        /* A rectangle by its #N: an edge added, or written `none`; its last edge taken away takes
         * the stroke. */
        {"#", 5, 4, "black", false,
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,stroke:(left:fine-rule,top:black))"
         "\n"},
        {"#", 5, 7, "none", false,
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,stroke:(left:none))\n"},
        {"#", 5, 7, "", false, "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n"},
        /* A shape's default outline (LANGUAGE §5) is a black line, written out by edge as one. */
        {"1", 8, 4, "rust", false,
         "\\rectangle(stroke:(top:rust,right:black,bottom:black,left:black),x:1in,y:1in,width:1in,"
         "height:1in)\n"},
        {"1", 8, 9, "2", true,
         "\\rectangle(stroke:(top:black,right:(paint:black,width:2pt),bottom:black,left:black),"
         "x:1in,y:1in,width:1in,height:1in)\n"},
        {"1", 8, 7, "none", false,
         "\\rectangle(stroke:(top:black,right:black,bottom:black,left:none),x:1in,y:1in,width:1in,"
         "height:1in)\n"},
        /* No stroke is written `none`; taken away, a shape without a fill draws its outline. */
        {"1", 8, 1, "none", false, "\\rectangle(stroke:none,x:1in,y:1in,width:1in,height:1in)\n"},
        {"2", 9, 7, "none", false,
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:(left:none))\n"},
        {"2", 9, 7, "", false, "\\rectangle(x:1in,y:1in,width:1in,height:1in)\n"},
        {"3", 10, 1, "none", false, "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:none)\n"},
        {"4", 11, 1, "none", true, "\\ellipse(stroke:none,x:1in,y:1in,width:1in,height:1in)\n"},
        {"5", 12, 1, "none", false,
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust,stroke:none)\n"},
        {"5", 12, 1, "", false, "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:rust)\n"}};

    for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); ++i)
    {
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, text));
        CHECK(build_named_files(&g, text, &built) && built.result);
        const litryn_result got = litryn_publishing_box_edit(
            built.result, g.source, (litryn_source_id){91}, 1,
            planned[i].box[0] == '#'  ? key
            : planned[i].box[0] < 'a' ? keys[planned[i].box[0] - '0']
                                      : planned[i].box,
            planned[i].field, planned[i].value, bytes, sizeof(bytes), &plan, planned[i].compact);
        if (got != LITRYN_OK || !plan.count)
        {
            fprintf(stderr, "edge planned %zu: %d, %zu edits\n", i, (int)got, plan.count);
        }
        CHECK(got == LITRYN_OK && plan.count);
        char expected[4096] = {0};
        const char *line = text;
        for (size_t k = 0; k < 2 + planned[i].line; ++k)
        {
            line = strchr(line, '\n') + 1;
        }
        memcpy(expected, text, (size_t)(line - text));
        strcat(expected, planned[i].after);
        strcat(expected, strchr(line, '\n') + 1);
        CHECK(apply_edit(&g, plan.edits, plan.count, expected));
        /* The edited source builds. */
        fixture h = {0};
        litryn_publishing_report again = {0};
        CHECK(prepare(&h, expected));
        CHECK(build_named_files(&h, expected, &again) && again.result);
        litryn_publishing_report_destroy(&again);
        destroy(&h);
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    /* A comment inside the stroke refuses. */
    {
        const char commented[] =
            "\\page(p1,width:8in,height:10in){\n"
            "\\frame(a,x:1in,y:1in,width:2in,height:1in,stroke:(top:black,-- c\n"
            "bottom:black)){A}\n"
            "}\n";
        fixture g = {0};
        litryn_publishing_report built = {0};
        CHECK(prepare(&g, commented));
        CHECK(build_named_files(&g, commented, &built) && built.result);
        strcpy(bytes, "untouched");
        CHECK(litryn_publishing_box_edit(built.result, g.source, (litryn_source_id){91}, 1, "a", 5,
                                         "white", bytes, sizeof(bytes), &plan,
                                         false) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !strcmp(bytes, "untouched"));
        litryn_publishing_report_destroy(&built);
        destroy(&g);
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS edge edit plans: an edge changed, added or removed; one line written out by edge");
    return true;
}

/* Counter styles' planner: a numbered kind's numbering, reset-at, mark-style or label-style,
 * written into its `for:` style or a new one, or removed; unchanged is no edit, misuse changes
 * nothing. */
static bool counter_style_plans(void)
{
    static const struct
    {
        const char *before;
        unsigned command, level;
        const char *kind;
        unsigned field;
        const char *value, *after;
    } edits[] = {
        {"\\paginate(t){A}\n", 1, 2, "", 0, "roman",
         "\\paginate(t){A}\n\\style(for: \\heading(level: 2), numbering: roman)\n"},
        {"\\paginate(t){A}\n", 2, 0, "", 0, "Plate {n:I}",
         "\\paginate(t){A}\n\\style(for: \\figure, numbering: \"Plate {n:I}\")\n"},
        {"\\paginate(t){A}\n", 2, 0, "plate", 0, "Plate {n:I}",
         "\\paginate(t){A}\n\\style(for: \\figure(kind: plate), numbering: \"Plate {n:I}\")\n"},
        {"\\paginate(t){A}\n", 3, 0, "", 0, "{p}{n}.",
         "\\paginate(t){A}\n\\style(for: \\list(kind: numbered), numbering: \"{p}{n}.\")\n"},
        {"\\paginate(t){A}\n", 4, 0, "", 0, "Tab. {n:I}",
         "\\paginate(t){A}\n\\style(for: \\table, numbering: \"Tab. {n:I}\")\n"},
        {"\\paginate(t){A}\n", 7, 0, "", 0, "arabic",
         "\\paginate(t){A}\n\\style(for: \\equation, numbering: arabic)\n"},
        {"\\paginate(t){A}\n", 4, 0, "", 1, "1",
         "\\paginate(t){A}\n\\style(for: \\table, reset-at: \\heading(level: 1))\n"},
        {"\\style(mark)\n\\paginate(t){A}\n", 5, 0, "", 2, "mark",
         "\\style(mark)\n\\paginate(t){A}\n\\style(for: \\footnote, mark-style: mark)\n"},
        /* Any numbered kind's label style. */
        {"\\style(label)\n\\paginate(t){A}\n", 1, 1, "", 3, "label",
         "\\style(label)\n\\paginate(t){A}\n\\style(for: \\heading(level: 1), label-style: "
         "label)\n"},
        {"\\style(label)\n\\style(for:\\figure,label-style:label)\n\\paginate(t){A}\n", 2, 0, "", 3,
         "", "\\style(label)\n\\paginate(t){A}\n"},
        /* A caption's label separator, in a for: \\caption style. */
        {"\\paginate(t){A}\n", 8, 0, "", 4, ": ",
         "\\paginate(t){A}\n\\style(for: \\caption, label-separator: \": \")\n"},
        {"\\style(for:\\caption,label-separator:\": \",italic:true)\n\\paginate(t){A}\n", 8, 0, "",
         4, " \\ ",
         "\\style(for:\\caption,label-separator:\" \\\\ \",italic:true)\n\\paginate(t){A}\n"},
        {"\\paginate(t){A}\n\\style(for: \\caption, label-separator: \"\")\n", 8, 0, "", 4, "",
         "\\paginate(t){A}\n"},
        {"\\style(for:\\heading(level:1),font-size:14pt)\n\\paginate(t){A}\n", 1, 1, "", 0,
         "Chapter {n}",
         "\\style(for:\\heading(level:1),numbering:\"Chapter {n}\",font-size:14pt)\n"
         "\\paginate(t){A}\n"},
        /* What the kind takes without it, here its own `none`, removes the option, and the
         * declaration left with its selector alone. */
        {"\\style(for:\\heading(level:1),numbering:arabic)\n\\paginate(t){A}\n", 1, 1, "", 0,
         "none", "\\paginate(t){A}\n"},
        {"\\style(for:\\heading(level:1),numbering:arabic,font-size:14pt)\n\\paginate(t){A}\n", 1,
         1, "", 0, "none", "\\style(for:\\heading(level:1),font-size:14pt)\n\\paginate(t){A}\n"},
        /* The general selector's value is what an exact one's elements take without their own. */
        {"\\style(for:\\heading,numbering:roman)\n\\style(for:\\heading(level:2),numbering:alpha,"
         "font-size:9pt)\n\\paginate(t){A}\n",
         1, 2, "", 0, "roman",
         "\\style(for:\\heading,numbering:roman)\n\\style(for:\\heading(level:2),font-size:9pt)\n"
         "\\paginate(t){A}\n"},
        {"\\style(label)\n\\style(other)\n\\style(for:\\figure,label-style:label)\n"
         "\\style(for:\\figure(kind:plate),label-style:other,numbering:roman)\n\\paginate(t){A}\n",
         2, 0, "plate", 3, "label",
         "\\style(label)\n\\style(other)\n\\style(for:\\figure,label-style:label)\n\\style(for:"
         "\\figure(kind:plate)"
         ",numbering:roman)\n\\paginate(t){A}\n"},
        {"\\style(for:\\equation,numbering:arabic,reset-at:none)\n\\paginate(t){A}\n", 7, 0, "", 1,
         "2",
         "\\style(for:\\equation,numbering:arabic,reset-at:\\heading(level:2))\n"
         "\\paginate(t){A}\n"},
        /* An empty value removes the option. */
        {"\\style(for:\\table,numbering:roman,font-size:9pt)\n\\paginate(t){A}\n", 4, 0, "", 0, "",
         "\\style(for:\\table,font-size:9pt)\n\\paginate(t){A}\n"},
        /* A declaration left holding its selector alone goes with its line. */
        {"\\paginate(t){A}\n\\style(for: \\heading(level: 2), numbering: roman)\n", 1, 2, "", 0, "",
         "\\paginate(t){A}\n"},
        {"\\style(for:\\figure(kind:plate),reset-at:none)\n\\paginate(t){\\figure(kind:plate){x}}"
         "\n",
         2, 0, "plate", 1, "", "\\paginate(t){\\figure(kind:plate){x}}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit;
        CHECK(litryn_publishing_counter_style(
                  r.result, f.source, (litryn_source_id){91}, 1, edits[i].command, edits[i].level,
                  edits[i].kind, edits[i].field, edits[i].value, strlen(edits[i].value), bytes,
                  sizeof(bytes), &edit) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    const char text[] = "\\style(for:\\figure,numbering:\"Fig. {n}\")\n\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);

    static const struct
    {
        unsigned command, level;
        const char *kind;
        unsigned field;
        const char *value;
        litryn_result expected;
    } others[] = {
        {2, 0, "", 0, "Fig. {n}", LITRYN_OK}, /* Unchanged: no edit. */
        /* What the elements take already: the kind's own numbering, another style's value. */
        {4, 0, "", 0, "arabic", LITRYN_OK},
        {1, 3, "", 0, "none", LITRYN_OK},
        {7, 0, "", 0, "none", LITRYN_OK},
        {5, 0, "", 0, "arabic", LITRYN_OK},
        {8, 0, "", 4, ". ", LITRYN_OK}, /* A caption's own separator. */
        {2, 0, "plate", 0, "Fig. {n}", LITRYN_OK},
        {2, 0, "figure", 0, "Fig. {n}", LITRYN_OK}, /* The default kind is every figure's. */
        {4, 0, "", 1, "", LITRYN_OK},               /* Nothing to remove: no edit. */
        {2, 0, "", 0, "{x}", LITRYN_ERROR_INVALID_ARGUMENT},
        {2, 0, "", 0, "Fig. {n", LITRYN_ERROR_INVALID_ARGUMENT},
        {1, 0, "", 0, "arabic", LITRYN_ERROR_INVALID_ARGUMENT}, /* A heading has a level. */
        {1, 7, "", 0, "arabic", LITRYN_ERROR_INVALID_ARGUMENT},
        {4, 1, "", 0, "arabic", LITRYN_ERROR_INVALID_ARGUMENT},      /* A table has none. */
        {4, 0, "plate", 0, "arabic", LITRYN_ERROR_INVALID_ARGUMENT}, /* Only figures. */
        {2, 0, "two words", 0, "arabic", LITRYN_ERROR_INVALID_ARGUMENT},
        {4, 0, "", 2, "x", LITRYN_ERROR_INVALID_ARGUMENT}, /* A mark style is a note's. */
        {5, 0, "", 2, "missing", LITRYN_ERROR_INVALID_ARGUMENT},
        {4, 0, "", 1, "7", LITRYN_ERROR_INVALID_ARGUMENT},
        {4, 0, "", 1, "page", LITRYN_ERROR_INVALID_ARGUMENT},
        {4, 0, "", 3, "1", LITRYN_ERROR_INVALID_ARGUMENT},
        {2, 0, "", 4, ": ", LITRYN_ERROR_INVALID_ARGUMENT}, /* A separator is a caption's. */
        {8, 0, "", 0, "arabic", LITRYN_ERROR_INVALID_ARGUMENT},
        {8, 0, "", 4, "0123456789abcdef", LITRYN_ERROR_INVALID_ARGUMENT},
        {8, 0, "", 4, "a\tb", LITRYN_ERROR_INVALID_ARGUMENT},
    };

    for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i)
    {
        char bytes[64] = "untouched";
        litryn_source_edit edit = {.insert_length = 9};
        CHECK(litryn_publishing_counter_style(
                  r.result, f.source, (litryn_source_id){91}, 1, others[i].command, others[i].level,
                  others[i].kind, others[i].field, others[i].value, strlen(others[i].value), bytes,
                  sizeof(bytes), &edit) == others[i].expected);
        CHECK(others[i].expected != LITRYN_OK || (!edit.insert_length && !edit.delete_length));
        CHECK(!strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* The label style a plate takes already from the general `for:` style, behind twenty later
     * figure styles that match first: as many as match are read, and none is written. */
    char many[2048];
    size_t used = (size_t)snprintf(many, sizeof(many),
                                   "\\style(label)\n\\style(for:\\figure,label-style:label)\n");
    for (unsigned k = 0; k < 20; ++k)
    {
        used += (size_t)snprintf(many + used, sizeof(many) - used,
                                 "\\style(for:\\figure,numbering:\"{n}.%u\")\n", k);
    }
    snprintf(many + used, sizeof(many) - used, "\\paginate(t){A}\n");
    CHECK(prepare(&f, many));
    CHECK(build_named_files(&f, many, &r));
    if (!r.result)
        fprintf(stderr, "many: outcome %u at %zu\n", (unsigned)r.outcome, r.origin.start);
    CHECK(r.result);
    {
        char bytes[64] = "untouched";
        litryn_source_edit edit = {.insert_length = 9};
        CHECK(litryn_publishing_counter_style(r.result, f.source, (litryn_source_id){91}, 1, 2, 0,
                                              "plate", 3, "label", 5, bytes, sizeof(bytes),
                                              &edit) == LITRYN_OK &&
              !edit.insert_length && !edit.delete_length && !strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    CHECK(outcome("\\style(for:\\figure,numbering:\"{q}\")\n", LITRYN_PUBLISHING_UNSUPPORTED));
    puts("PASS counter style plans: every numbered kind's numbering, reset-at, mark-style and "
         "label-style, and a caption's label-separator, added to a for: style or declared, "
         "replaced or removed, misuse refused");
    return true;
}

/* An inline format with nothing in its braces is warned of at the whole command (4600), never
 * refused: whitespace is not empty, a body of text is not, an atom's `{}` only ends its name, and
 * a heading keeps its own problem. */
static bool empty_body_warnings(void)
{
    static const char text[] =
        "\\style(x, italic: true)\n"
        "\\paginate(t){A \\emph{}B \\strong{} \\strike{} \\underline{}C "
        "\\color((r: 200, g: 0, b: 0)){}D \\format(x){} \\nobreak{} \\link(target: "
        "\"https://a.org\"){} "
        "\\nobreak{ }E \\emph{ } \\strong{F} \\color((r: 9, g: 9, b: 9)){G} \\tab()H\n\n"
        "\\footnote{\\emph{}}}\n";
    static const char *const warned[] = {
        "\\emph{}B",       "\\strong{} ", "\\strike{}",   "\\underline{}",
        "\\color((r: 200", "\\format(x)", "\\nobreak{} ", "\\link(target: \"https",
        "\\emph{}}}"};
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result && r.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    size_t found = 0;
    for (size_t i = 0; i < v.warning_count; ++i)
    {
        CHECK(v.warnings[i].kind == LITRYN_PUBLISHING_WARNING_EMPTY_BODY);
        const char *at = text + v.warnings[i].origin.start;
        CHECK(found < sizeof(warned) / sizeof(*warned) &&
              !strncmp(at, warned[found], strlen(warned[found])) &&
              at[v.warnings[i].origin.length - 1] == '}');
        ++found;
    }
    CHECK(found == sizeof(warned) / sizeof(*warned));
    CHECK(strstr(litryn_publishing_warning_message(LITRYN_PUBLISHING_WARNING_EMPTY_BODY),
                 "remove it"));
    litryn_publishing_destroy(r.result);
    destroy(&f);
    puts("PASS an inline format with nothing in its braces is warned of at the whole command");
    return true;
}

/* What stands wholly past the bleed and slug of a page it is on is warned of once (4005), at the
 * object: a page's own, an object in a group by its map, a use by its artwork, and each object of
 * a decoration that one of its papers leaves off the page. One touching the page, one whose box
 * its page gives, a spread's own and anything on a non-printing layer are not. */
static bool off_page_warnings(void)
{
    static const struct
    {
        const char *text;
        const char *warned[4];
    } cases[] = {
        {"\\page(p,width:4in,height:4in,bleed:1in/"
         "8){\\rectangle(x:5in,y:0in,width:1in,height:1in,fill:black)"
         "\\line(x:0in,y:-1in,to:(x:1in,y:0in))\\ellipse(x:4in,y:1in,width:1in,height:1in,fill:"
         "black)"
         "\\frame(f,x:0in,y:5in,width:1in,height:1in){A}}\n",
         {"(x:5in", "(x:0in,y:-1in", "(f,"}},
        /* Its group's map counts: turned or moved onto the page, or off it. */
        {"\\page(p,width:4in,height:4in){\\group(x:-6in){\\rectangle(x:7in,y:0in,width:1in,"
         "height:1in,fill:black)}\\group(x:6in){\\rectangle(width:1in,height:1in,fill:black)}}\n",
         {"(x:6in"}},
        /* A use, by what its artwork shows; with part of it on the page, none. */
        {"\\artwork(mark){\\rectangle(x:1in,y:0in,width:1in,height:1in,fill:black)}\n"
         "\\page(p,width:4in,height:4in){\\mark(x:2in)\\mark(x:4in,y:0in)}\n",
         {"(x:4in"}},
        /* A decoration written for one paper, on a smaller one: its foot, not its head. */
        {"\\artwork(deck){\\line(x:0in,y:1in,to:(x:1in,y:0in))\\frame(x:1in,y:9in,width:1in,"
         "height:1in){\\page-number}}\n\\document(decorations:deck)\n"
         "\\page(a,width:8in,height:11in)\n\\page(b,width:4in,height:4in)\n",
         {"(x:1in,y:9in"}},
        {"\\page(p,width:4in,height:4in){\\frame(f,area:page){A}}\n", {NULL}},
        {"\\spread{\\page(a,width:4in,height:4in)\\page(b,width:4in,height:4in)"
         "\\rectangle(x:5in,y:1in,width:1in,height:1in,fill:black)}\n",
         {NULL}},
        {"\\document(layers:[art,notes],default-layer:art,non-printing:[notes])\n"
         "\\page(p,width:4in,height:4in){\\rectangle(x:5in,y:0in,width:1in,height:1in,layer:notes,"
         "fill:black)"
         "}\n",
         {NULL}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        const char *const text = cases[i].text;
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, text));
        CHECK(build_named_files(&f, text, &r) && r.result && r.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
        size_t found = 0;
        for (size_t k = 0; k < v.warning_count; ++k)
        {
            CHECK(v.warnings[k].kind == LITRYN_PUBLISHING_WARNING_OFF_PAGE);
            const char *const want = found < 4 ? cases[i].warned[found] : NULL;
            const char *const at = strchr(text + v.warnings[k].origin.start, '(');
            CHECK(want && at && !strncmp(at, want, strlen(want)));
            ++found;
        }
        CHECK(found == 4 || !cases[i].warned[found]);
        litryn_publishing_destroy(r.result);
        destroy(&f);
    }
    puts("PASS an object wholly off a page it is on is warned of once, decorations' too");
    return true;
}

/* Page numbering's planner: numbering: or start: on a designed page or a paginate, added after
 * the subject or replacing the value; unchanged is no edit, and misuse changes nothing. */
static bool page_numbering_plans(void)
{
    static const struct
    {
        const char *before, *owner;
        unsigned field;
        const char *value, *after;
    } edits[] = {
        {"\\page(p,width:4in,height:4in)\n", "p", 0, "roman",
         "\\page(p,numbering:roman,width:4in,height:4in)\n"},
        {"\\page(p,width:4in,height:4in,numbering:roman)\n", "p", 0, "A-{n}",
         "\\page(p,width:4in,height:4in,numbering:\"A-{n}\")\n"},
        {"\\page(p,width:4in,height:4in,numbering:roman)\n", "p", 0, "none",
         "\\page(p,width:4in,height:4in,numbering:none)\n"},
        {"\\paginate(t,width:4in,height:4in){A}\n", "t", 1, "5",
         "\\paginate(t,start:5,width:4in,height:4in){A}\n"},
        {"\\paginate(t,width:4in,height:4in){A}\n", "t", 1, "4294967295",
         "\\paginate(t,start:4294967295,width:4in,height:4in){A}\n"},
        /* An empty value removes the option. */
        {"\\page(p,width:4in,height:4in,numbering:roman)\n", "p", 0, "",
         "\\page(p,width:4in,height:4in)\n"},
        {"\\paginate(t,start:5,width:4in,height:4in){A}\n", "t", 1, "",
         "\\paginate(t,width:4in,height:4in){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit;
        CHECK(litryn_publishing_page_numbering(r.result, f.source, (litryn_source_id){91}, 1,
                                               edits[i].owner, edits[i].field, edits[i].value,
                                               strlen(edits[i].value), bytes, sizeof(bytes),
                                               &edit) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    const char text[] = "\\page(p,width:4in,height:4in,numbering:\"A-{n:i}\",start:3)\n"
                        "\\paginate(t,width:4in,height:4in){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);

    static const struct
    {
        const char *owner;
        unsigned field;
        const char *value;
        litryn_result expected;
    } others[] = {
        {"p", 0, "A-{n:i}", LITRYN_OK}, /* Unchanged: no edit. */
        {"p", 1, "3", LITRYN_OK},
        {"t", 0, "", LITRYN_OK}, /* None written: nothing to remove. */
        {"p", 0, "{n} of", LITRYN_ERROR_INVALID_ARGUMENT},
        {"p", 0, "greek", LITRYN_ERROR_INVALID_ARGUMENT},
        {"p", 1, "0", LITRYN_ERROR_INVALID_ARGUMENT},
        {"p", 1, "4294967296", LITRYN_ERROR_INVALID_ARGUMENT}, /* Past a page number's width. */
        {"p", 1, "x", LITRYN_ERROR_INVALID_ARGUMENT},
        {"@t/1", 0, "roman", LITRYN_ERROR_INVALID_ARGUMENT}, /* A generated page: its paginate. */
        {"q", 0, "roman", LITRYN_ERROR_INVALID_ARGUMENT},
    };

    for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i)
    {
        char bytes[64] = "untouched";
        litryn_source_edit edit = {.insert_length = 9};
        CHECK(litryn_publishing_page_numbering(r.result, f.source, (litryn_source_id){91}, 1,
                                               others[i].owner, others[i].field, others[i].value,
                                               strlen(others[i].value), bytes, sizeof(bytes),
                                               &edit) == others[i].expected);
        CHECK(others[i].expected != LITRYN_OK || (!edit.insert_length && !edit.delete_length));
        CHECK(!strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS page numbering plans: added, replaced, removed, unchanged and refused");
    return true;
}

/* A header's or footer's value as an editor writes it: by slot, kind and text. */
typedef struct margin_case
{
    const char *before, *owner;
    unsigned field;
    unsigned char kinds[LITRYN_PUBLISHING_MARGIN_SLOTS];
    const char *texts[LITRYN_PUBLISHING_MARGIN_SLOTS];
    const char *after;
} margin_case;

static litryn_result margin_edit(const fixture *f, const litryn_publishing *p, const margin_case *m,
                                 char *bytes, size_t capacity, litryn_source_edit *edit)
{
    size_t lengths[LITRYN_PUBLISHING_MARGIN_SLOTS];
    for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        lengths[k] = m->texts[k] ? strlen(m->texts[k]) : 0;
    }
    return litryn_publishing_margin_text_edit(p, f->source, (litryn_source_id){91}, 1, m->owner,
                                              m->field, m->kinds, m->texts, lengths, bytes,
                                              capacity, edit);
}

/* Headers and footers as Properties reads and writes them (LANGUAGE "Headers and footers"). */
static bool margin_text_plans(void)
{
    enum
    {
        U = LITRYN_PUBLISHING_MARGIN_UNSET,
        N = LITRYN_PUBLISHING_MARGIN_NONE,
        T = LITRYN_PUBLISHING_MARGIN_TEXT
    };

    {
        /* A NUL has no C string spelling. The source survives, and the temporary
         * buffer still belongs to the allocator at its full byte count. */
        const char text[] = "\\document(header:{A\0B})\n\\paginate(t){Text}\n";
        fixture f = {0};
        litryn_publishing_report r = {0};
        test_allocator_state memory = {0};
        litryn_publishing_view v;
        CHECK(prepare_bytes(&f, text, sizeof(text) - 1));
        CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK);
        CHECK(r.result && litryn_publishing_get(r.result, &v) == LITRYN_OK);
        CHECK(v.document_margins[0].kinds[0] == LITRYN_PUBLISHING_MARGIN_OTHER);
        litryn_publishing_report_destroy(&r);
        CHECK(!memory.live_count && !memory.metadata_error);
        destroy(&f);
    }
    {
        /* Read: each slot's kind, a text's origin between its braces. */
        const char text[] = "\\document(binding: left, footer: {Page \\page-number},\n"
                            "  header: (first: none, left: {A \\emph{b}}, rest: {x}))\n"
                            "\\paginate(t, header: none){A}\n"
                            "\\page(p, footer: (left: {L}, right: {R})){}\n";
        fixture f = {0};
        litryn_publishing_report r = {0};
        litryn_publishing_view v;
        CHECK(prepare(&f, text));
        CHECK(build_named_files(&f, text, &r) && r.result &&
              litryn_publishing_get(r.result, &v) == LITRYN_OK);
        const litryn_publishing_margin_written *footer = &v.document_margins[1];
        CHECK(footer->kinds[0] == T && !footer->kinds[1] && footer->texts[0].length == 17 &&
              !memcmp(text + footer->texts[0].start, "Page \\page-number", 17));
        const litryn_publishing_margin_written *header = &v.document_margins[0];
        CHECK(!header->kinds[0] && header->kinds[1] == N && header->kinds[2] == T &&
              !header->kinds[3] && header->kinds[4] == T && header->texts[2].length == 10 &&
              !memcmp(text + header->texts[2].start, "A \\emph{b}", 10));
        CHECK(header->value.length && text[header->value.start] == '(');
        const litryn_publishing_sequence *flow = v.sequences;
        CHECK(v.sequence_count == 1 && flow->margin_written[0].kinds[0] == N &&
              !flow->margin_written[1].value.length);
        bool found = false;
        for (size_t i = 0; i < v.page_count; ++i)
        {
            if (!strcmp(litryn_publishing_page_at(v.order, i).id, "p"))
            {
                const litryn_publishing_margin_written *w =
                    &litryn_publishing_page_definition_at(v.order, i)->margin_written[1];
                found = w->kinds[2] == T && w->kinds[3] == T && text[w->texts[3].start] == 'R' &&
                        w->texts[3].length == 1;
                /* What it shows: the document's header by its side, left or else rest, and its
                 * own footer's side (1 + level * slots + slot). */
                const bool left = litryn_publishing_page_definition_at(v.order, i)->side == 1;
                found = found && litryn_publishing_page_definition_at(v.order, i)->side &&
                        litryn_publishing_margin_shown(&v, i, 0) == (left ? 3u : 5u) &&
                        litryn_publishing_margin_shown(&v, i, 1) == (left ? 13u : 14u);
            }
            else
            {
                /* The paginate's own `none`, and the document's whole footer. */
                CHECK(litryn_publishing_page_definition_at(v.order, i)->sequence == 0 &&
                      litryn_publishing_margin_shown(&v, i, 0) == 11 &&
                      litryn_publishing_margin_shown(&v, i, 1) == 1);
            }
        }
        CHECK(found && !litryn_publishing_margin_shown(&v, v.page_count, 0));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    static const margin_case edits[] = {
        /* Written, replaced and removed on the document. */
        {"\\paginate(t){A}\n",
         "",
         1,
         {T},
         {"\\page-number"},
         "\\paginate(t){A}\n\\document(footer: {\\page-number})\n"},
        {"\\document(size: a5)\n\\paginate(t){A}\n",
         "",
         0,
         {T},
         {"Draft\\tab\\tab x"},
         "\\document(header: {Draft\\tab\\tab x}, size: a5)\n"
         "\\paginate(t){A}\n"},
        {"\\document(footer: {x})\n\\paginate(t){A}\n",
         "",
         1,
         {N},
         {0},
         "\\document(footer: none)\n\\paginate(t){A}\n"},
        {"\\document(size: a5, footer: {x})\n\\paginate(t){A}\n",
         "",
         1,
         {U},
         {0},
         "\\document(size: a5)\n\\paginate(t){A}\n"},
        /* By page: a record of the keys, in their order. */
        {"\\document(binding: left, footer: {x})\n\\paginate(t){A}\n",
         "",
         1,
         {U, N, T, T, U},
         {0, 0, "L", "\\tab\\tab R", 0},
         "\\document(binding: left, footer: (first: none, left: {L}, right: {\\tab\\tab R}))\n"
         "\\paginate(t){A}\n"},
        /* On a paginate, and on a designed page. */
        {"\\paginate(t){A}\n",
         "t",
         0,
         {U, N, U, U, T},
         {0, 0, 0, 0, "\\ref(\\heading)"},
         "\\paginate(t, header: (first: none, rest: {\\ref(\\heading)})){A}\n"},
        {"\\paginate{A}\n\\page(p, width: 4in, height: 4in){}\n",
         "p",
         1,
         {T},
         {"P"},
         "\\paginate{A}\n"
         "\\page(p, footer: {P}, width: 4in, height: 4in){}\n"},
    };
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        char bytes[256];
        litryn_source_edit edit;
        CHECK(margin_edit(&f, r.result, &edits[i], bytes, sizeof(bytes), &edit) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    const char text[] = "\\document(footer: {x})\n\\paginate(t){A}\n"
                        "\\page(p, width: 4in, height: 4in){}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);

    static const struct
    {
        margin_case m;
        litryn_result expected;
    } others[] = {
        {{NULL, "", 1, {T}, {"x"}, 0}, LITRYN_OK}, /* Unchanged: no edit. */
        {{NULL, "t", 1, {U}, {0}, 0}, LITRYN_OK},  /* None written: nothing to remove. */
        {{NULL, "", 1, {T}, {"a}b{"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
        {{NULL, "", 1, {T}, {"a\\"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
        {{NULL, "", 1, {T}, {"a\nb"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
        {{NULL, "", 1, {U, U, T}, {0, 0, "L"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT}, /* No binding. */
        {{NULL, "p", 1, {U, T}, {0, "F"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT}, /* first on a page. */
        {{NULL, "", 1, {T, T}, {"a", "b"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
        {{NULL, "", 2, {T}, {"a"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
        {{NULL, "@t/1", 1, {T}, {"a"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
        {{NULL, "q", 1, {T}, {"a"}, 0}, LITRYN_ERROR_INVALID_ARGUMENT},
    };

    for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i)
    {
        char bytes[64] = "untouched";
        litryn_source_edit edit = {.insert_length = 9};
        CHECK(margin_edit(&f, r.result, &others[i].m, bytes, sizeof(bytes), &edit) ==
              others[i].expected);
        CHECK(others[i].expected != LITRYN_OK || (!edit.insert_length && !edit.delete_length));
        CHECK(!strcmp(bytes, "untouched"));
    }
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS headers and footers: read by slot, written as text, none or by page, removed, "
         "unchanged and refused");
    return true;
}

/* `n` bytes of a numbering format's prefix: letters, `a` to `z` over again. */
static char *format_prefix(size_t n)
{
    char *prefix = malloc(n + 1);
    for (size_t i = 0; prefix && i < n; ++i)
    {
        prefix[i] = (char)('a' + i % 26);
    }
    if (prefix)
    {
        prefix[n] = 0;
    }
    return prefix;
}

/* Formats held whole from a build failing at allocation `failure` (0: none): the `for:` style's
 * `prefix{n}` in the graph and in its semantic index, the heading's label it makes, the
 * paginate's `prefix{n:i}` and its page's label; or the build failed as the allocation did, with
 * nothing left held. `done` when the build made fewer allocations than `failure`. */
static bool formats_whole(const fixture *f, const char *prefix, size_t failure, bool *done)
{
    test_allocator_state memory = {.fail_on_attempt = failure};
    litryn_publishing_report r = {0};
    const litryn_result made =
        litryn_publishing_build_libraries(test_allocator_make(&memory), f->source,
                                          (litryn_source_id){91}, f->authored, NULL, NULL, &r);
    const size_t n = strlen(prefix);
    if (made == LITRYN_OK && r.outcome == LITRYN_PUBLISHING_READY)
    {
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.page_count == 1 &&
              v.sequence_count == 1);
        const litryn_publishing_numbering *paged = &v.sequences[0].numbering;
        CHECK(paged->format && paged->style == LITRYN_PUBLISHING_NUMBERING_ROMAN &&
              paged->prefix_length == n && !memcmp(paged->prefix, prefix, n));
        CHECK(litryn_publishing_page_definition_at(v.order, 0)->label_prefix == n &&
              strlen(litryn_publishing_page_at(v.order, 0).label) == n + 1 &&
              !memcmp(litryn_publishing_page_at(v.order, 0).label, prefix, n) &&
              !strcmp(litryn_publishing_page_at(v.order, 0).label + n, "i"));
        bool styled = false;
        for (size_t i = 0; i < v.style_count; ++i)
        {
            const litryn_semantic_numbering *own = &v.styles[i].numbering;
            styled |= own->length == n + 3 && !memcmp(own->format, prefix, n) &&
                      !memcmp(own->format + n, "{n}", 3);
        }
        const litryn_semantic_index *x = litryn_publishing_semantics(r.result);
        const litryn_semantic_style *counted = x->styles.data;
        bool indexed = false;
        for (size_t i = 0; i < x->styles.length; ++i)
        {
            indexed |= counted[i].numbering.length == n + 3 &&
                       !memcmp(counted[i].numbering.format, prefix, n);
        }
        const litryn_semantic_entry *heading = litryn_semantic_find_label(x, "h");
        CHECK(styled && indexed && heading);
        const char *const label = label_of(x, heading);
        CHECK(strlen(label) == n + 1 && !memcmp(label, prefix, n) && !strcmp(label + n, "1"));
    }
    else
    {
        CHECK(failure && made == LITRYN_ERROR_OUT_OF_MEMORY && !r.result);
    }
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    *done = memory.attempts < failure;
    return true;
}

/* A numbering format of any length (LANGUAGE §12 "Limits", DEVELOPMENT "No artificial limits"):
 * a counter's format of 47, 48, 49 and 300 bytes, a page format's prefix of 47 and 48 bytes and a
 * page label of 63 and 64, each held whole by the graph, its semantic index and its pages, through
 * every allocation failure of the build at 300; the planners write a 300-byte format whole, a
 * quote in it escaped. An empty format is refused as before. */
static bool numbering_formats_whole(void)
{
    static const size_t lengths[] = {1, 44, 45, 46, 47, 48, 62, 63, 297};
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        const size_t n = lengths[k];
        char *prefix = format_prefix(n);
        const size_t capacity = 2 * n + 256;
        char *source = malloc(capacity);
        CHECK(prefix && source);
        const int written = snprintf(source, capacity,
                                     "\\style(for:\\heading(level:1),numbering:\"%s{n}\")\n"
                                     "\\paginate(t,width:4in,height:4in,numbering:\"%s{n:i}\"){"
                                     "\\heading(h){T}}\n",
                                     prefix, prefix);
        CHECK(written > 0 && (size_t)written < capacity);
        fixture f = {0};
        CHECK(prepare(&f, source));
        bool done = false;
        CHECK(formats_whole(&f, prefix, 0, &done));
        for (size_t failure = 1; n == 297 && !done; ++failure)
        {
            CHECK(formats_whole(&f, prefix, failure, &done));
        }
        destroy(&f);
        free(source);
        free(prefix);
    }

    /* The planners write a 300-byte format whole, its quote escaped: a heading's and a page's. */
    char *prefix = format_prefix(295);
    char *bytes = malloc(1024);
    CHECK(prefix && bytes);
    prefix[100] = '"';
    static const char before[] = "\\paginate(t,width:4in,height:4in){A}\n";
    for (unsigned planner = 0; planner < 2; ++planner)
    {
        const char *mark = planner ? "{n}" : "{n:a}";
        char value[320], after[700];
        snprintf(value, sizeof(value), "%s%s", prefix, mark);
        CHECK(strlen(value) == (planner ? 298u : 300u));
        if (planner)
        {
            snprintf(after, sizeof(after),
                     "%s\\style(for: \\heading(level: 1), numbering: \"%.100s\\\"%s%s\")\n", before,
                     prefix, prefix + 101, mark);
        }
        else
        {
            snprintf(after, sizeof(after),
                     "\\paginate(t,numbering:\"%.100s\\\"%s%s\",width:4in,height:4in){A}\n", prefix,
                     prefix + 101, mark);
        }
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, before));
        CHECK(build_named_files(&f, before, &r) && r.result);
        litryn_source_edit edit;
        CHECK((planner ? litryn_publishing_counter_style(r.result, f.source, (litryn_source_id){91},
                                                         1, 1, 1, "", 0, value, strlen(value),
                                                         bytes, 1024, &edit)
                       : litryn_publishing_page_numbering(
                             r.result, f.source, (litryn_source_id){91}, 1, "t", 0, value,
                             strlen(value), bytes, 1024, &edit)) == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    free(bytes);
    free(prefix);

    /* An empty format is refused, a counter's and a page's. */
    CHECK(
        outcome("\\style(for:\\heading(level:1),numbering:\"\")\n", LITRYN_PUBLISHING_UNSUPPORTED));
    CHECK(outcome("\\paginate(t,numbering:\"\"){A}\n", LITRYN_PUBLISHING_UNSUPPORTED));
    litryn_semantic_numbering read;
    CHECK(!litryn_semantic_numbering_read("", 0, true, &read) &&
          !litryn_semantic_numbering_read("a\x01{n}", 5, true, &read));
    puts("PASS numbering formats of 47, 48, 49 and 300 bytes, page prefixes of 47 and 48 and page "
         "labels of 63 and 64 held whole, through every allocation failure; planned whole; an "
         "empty format refused");
    return true;
}

/* Print colour in the shape inspector (LANGUAGE §5): a shape's fill, or a line's stroke,
 * written as a CMYK record, its `overprint:` written, replaced or removed, and the document's CMYK
 * profile written into \document; malformed values refuse and write nothing. */
static bool print_colour_plans(void)
{
    static const char text[] =
        "\\page(p,width:4in,height:4in){\n"
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))\n"
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black,overprint:fill)\n"
        "\\line(x:0in,y:0in,to:(x:1in,y:0in))\n"
        "}\n";

    static const struct
    {
        const char *graphic;
        unsigned kind; /* 0 paint, 1 overprint. */
        const char *value, *after;
    } edits[] = {
        {"#0", 0, "(c: 80%, m: 10.5%, y: 0%, k: 20%)",
         "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(c:80%,m:10.5%,y:0%,k:20%))"},
        {"#1", 0, "(c: 0%, m: 0%, y: 0%, k: 100%)",
         "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(c:0%,m:0%,y:0%,k:100%),"
         "overprint:fill)"},
        {"#2", 0, "(c: 0%, m: 0%, y: 0%, k: 60%)",
         "\\line(stroke:(c:0%,m:0%,y:0%,k:60%),x:0in,y:0in,to:(x:1in,y:0in))"},
        {"#0", 1, "both",
         "\\rectangle(overprint:both,x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))"},
        {"#1", 1, "stroke",
         "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black,overprint:stroke)"},
        {"#1", 1, "none", "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)"},
        {"#2", 1, "stroke", "\\line(overprint:stroke,x:0in,y:0in,to:(x:1in,y:0in))"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, text));
        CHECK(build_named_files(&f, text, &r) && r.result);
        char bytes[128];
        litryn_source_edit edit = {0};
        CHECK((edits[i].kind
                   ? litryn_publishing_graphic_overprint(r.result, f.source, (litryn_source_id){91},
                                                         1, edits[i].graphic, edits[i].value, bytes,
                                                         sizeof(bytes), &edit)
                   : litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1,
                                                     edits[i].graphic, edits[i].value, bytes,
                                                     sizeof(bytes), &edit)) == LITRYN_OK);
        CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
        char after[1024] = {0};
        CHECK(litryn_source_copy(f.source, 2, 0, litryn_source_length(f.source), after) ==
              LITRYN_OK);
        if (!strstr(after, edits[i].after))
        {
            fprintf(stderr, "print colour plan %zu:\n%s\n", i, after);
        }
        CHECK(holds(after, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    char bytes[128] = "untouched";
    litryn_source_edit edit = {.insert_length = 7};
    /* Unchanged is no edit: the second shape already overprints its fill, the first not at all. */
    CHECK(litryn_publishing_graphic_overprint(r.result, f.source, (litryn_source_id){91}, 1, "#1",
                                              "fill", bytes, sizeof(bytes), &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    CHECK(litryn_publishing_graphic_overprint(r.result, f.source, (litryn_source_id){91}, 1, "#0",
                                              "none", bytes, sizeof(bytes), &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    /* A share past 100, three decimals, a trailing zero, a leading zero, a missing channel, an
     * unknown word, and a line's fill: each refuses and writes nothing. */
    static const char *const paints[] = {
        "(c: 101%, m: 0%, y: 0%, k: 0%)",  "(c: 1.234%, m: 0%, y: 0%, k: 0%)",
        "(c: 1.50%, m: 0%, y: 0%, k: 0%)", "(c: 01%, m: 0%, y: 0%, k: 0%)",
        "(c: 1%, m: 0%, y: 0%)",           "(c:1%,m:0%,y:0%,k:0%)"};
    for (size_t i = 0; i < sizeof(paints) / sizeof(*paints); ++i)
    {
        CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, "#0",
                                              paints[i], bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_publishing_graphic_overprint(r.result, f.source, (litryn_source_id){91}, 1, "#0",
                                              "maybe", bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_graphic_overprint(r.result, f.source, (litryn_source_id){91}, 1, "#2",
                                              "fill", bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!strcmp(bytes, "untouched"));
    /* The CMYK profile: a project path ending in .icc or .icm, written as identity fields are; an
     * empty one, another file and another field refuse. */
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 4, "",
                                              0, bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 4,
                                              "press.png", 9, bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 9,
                                              "a.icc", 5, bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 4,
                                              "profiles/press.icc", 18, bytes, sizeof(bytes),
                                              &edit) == LITRYN_OK);
    CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
    char declared[1024] = {0};
    CHECK(litryn_source_copy(f.source, 2, 0, litryn_source_length(f.source), declared) ==
          LITRYN_OK);
    CHECK(holds(declared, "}\n\\document(cmyk-profile: \"profiles/press.icc\")\n"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS print colour plans: CMYK paint, overprint written, replaced and removed, the CMYK "
         "profile; malformed values refused");
    return true;
}

/* `\document(non-printing: [...])` over forty layers: the layers named by index in any order are
 * spelled bottom first, an unchanged set is no edit, a layer named twice or past the last refuses,
 * and a failed allocation leaves the edit as it was. */
static bool many_non_printing_layers(void)
{
    char before[1024] = "\\document(layers:[";
    size_t used = strlen(before);
    for (unsigned k = 0; k < 40; ++k)
    {
        used += (size_t)snprintf(before + used, sizeof(before) - used, "%sL%u", k ? "," : "", k);
    }
    CHECK(snprintf(before + used, sizeof(before) - used,
                   "],default-layer:L0,non-printing:[L17])\n\\paginate(t){A}\n") > 0);
    fixture f = {0};
    CHECK(prepare(&f, before));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.outcome == LITRYN_PUBLISHING_READY);
    char bytes[512];
    litryn_source_edit edit = {.insert_length = 9};
    static const size_t same[] = {17}, wanted[] = {39, 3, 25}, twice[] = {3, 3}, past[] = {40};
    CHECK(litryn_publishing_document_non_printing(r.result, f.source, (litryn_source_id){91}, 1,
                                                  same, 1, bytes, sizeof(bytes),
                                                  &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    CHECK(litryn_publishing_document_non_printing(r.result, f.source, (litryn_source_id){91}, 1,
                                                  twice, 2, bytes, sizeof(bytes),
                                                  &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_document_non_printing(r.result, f.source, (litryn_source_id){91}, 1,
                                                  past, 1, bytes, sizeof(bytes),
                                                  &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    edit = (litryn_source_edit){.insert_length = 9};
    memory.fail_on_attempt = memory.attempts + 1;
    CHECK(litryn_publishing_document_non_printing(r.result, f.source, (litryn_source_id){91}, 1,
                                                  wanted, 3, bytes, sizeof(bytes),
                                                  &edit) == LITRYN_ERROR_OUT_OF_MEMORY &&
          edit.insert_length == 9 && !edit.delete_length);
    memory.fail_on_attempt = 0;
    CHECK(litryn_publishing_document_non_printing(r.result, f.source, (litryn_source_id){91}, 1,
                                                  wanted, 3, bytes, sizeof(bytes),
                                                  &edit) == LITRYN_OK);
    char after[1024];
    memcpy(after, before, sizeof(after));
    char *field = strstr(after, "[L17]");
    CHECK(field);
    const char *rest = strstr(before, "[L17]") + 5;
    CHECK(snprintf(field, sizeof(after) - (size_t)(field - after), "[L3,L25,L39]%s", rest) > 0);
    CHECK(apply_edit(&f, &edit, 1, after));
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    destroy(&f);
    puts("PASS non-printing over forty layers: spelled bottom first, refusals, OOM");
    return true;
}

/* The document's identity (LANGUAGE §7): \document(title:, author:, description:, keywords:)
 * reads into the graph, and the planner writes one field: into \document, or a new one. */
static bool document_identity(void)
{
    static const struct
    {
        const char *before;
        unsigned field;
        const char *value, *after;
    } edits[] = {
        {"\\paginate(t){A}\n", 0, "Lower Reach",
         "\\paginate(t){A}\n\\document(title: \"Lower Reach\")\n"},
        {"\\document(title:\"Old\")\n\\paginate(t){A}\n", 0, "A \"new\" one",
         "\\document(title:\"A \\\"new\\\" one\")\n\\paginate(t){A}\n"},
        {"\\document(title:\"Old\")\n\\paginate(t){A}\n", 3, "river,  survey ,",
         "\\document(keywords:[\"river\",\"survey\"],title:\"Old\")\n"
         "\\paginate(t){A}\n"},
        /* Clearing removes the field, as an empty one reads as no value; the last one its list. */
        {"\\document(title:\"Old\",keywords:[\"k\"])\n\\paginate(t){A}\n", 0, "",
         "\\document(keywords:[\"k\"])\n\\paginate(t){A}\n"},
        {"\\document(title:\"Old\",keywords:[\"k\"])\n\\paginate(t){A}\n", 3, " , ",
         "\\document(title:\"Old\")\n\\paginate(t){A}\n"},
        {"\\document(author: \"Ann\")\n\\paginate(t){A}\n", 1, "",
         "\\document\n\\paginate(t){A}\n"},
        /* A \document without options takes its first in a new list after its name. */
        {"\\document\n\\paginate(t){A}\n", 1, "Ann",
         "\\document(author: \"Ann\")\n\\paginate(t){A}\n"},
        /* The baseline grid (LANGUAGE §4): points, written in points. */
        {"\\paginate(t){A}\n", 5, "12", "\\paginate(t){A}\n\\document(baseline-grid: 12pt)\n"},
        {"\\document(baseline-grid:6pt)\n\\paginate(t){A}\n", 5, "12.5",
         "\\document(baseline-grid:12.5pt)\n\\paginate(t){A}\n"},
        {"\\document(title:\"T\")\n\\paginate(t){A}\n", 6, "0",
         "\\document(baseline-grid-start:0pt,title:\"T\")\n\\paginate(t){A}\n"},
        /* The paper's colour and the slug (LANGUAGE §5, §7); empty removes either. */
        {"\\paginate(t){A}\n", 7, "white", "\\paginate(t){A}\n\\document(paper: white)\n"},
        {"\\let(cream:(r:250,g:244,b:230))\n\\document(paper:white)\n\\paginate(t){A}\n", 7,
         "cream", "\\let(cream:(r:250,g:244,b:230))\n\\document(paper:cream)\n\\paginate(t){A}\n"},
        {"\\document(paper:white,title:\"T\")\n\\paginate(t){A}\n", 7, "",
         "\\document(title:\"T\")\n\\paginate(t){A}\n"},
        {"\\document(title:\"T\")\n\\paginate(t){A}\n", 8, "0.5",
         "\\document(slug:0.5in,title:\"T\")\n\\paginate(t){A}\n"},
        {"\\document(title:\"T\", slug: (bottom: 1in))\n\\paginate(t){A}\n", 8, "",
         "\\document(title:\"T\")\n\\paginate(t){A}\n"},
    };

    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        fixture f = {0};
        litryn_publishing_report r = {0};
        CHECK(prepare(&f, edits[i].before));
        CHECK(build_named_files(&f, edits[i].before, &r) && r.result);
        char bytes[512];
        litryn_source_edit edit;
        const litryn_result planned = litryn_publishing_document_identity(
            r.result, f.source, (litryn_source_id){91}, 1, edits[i].field, edits[i].value,
            strlen(edits[i].value), bytes, sizeof(bytes), &edit);
        CHECK(planned == LITRYN_OK);
        CHECK(apply_edit(&f, &edit, 1, edits[i].after));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    /* Read back; an unchanged value is no edit; a control character is no value. */
    const char text[] =
        "\\document(title:\"T\",author:\"A\",description:\"D\",keywords:[\"k\",\"l\"])\n"
        "\\paginate(t){A}\n";
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
    CHECK(v.identity_length[3] == 4 && !memcmp(v.identity[3], "k, l", 4) &&
          v.identity_length[1] == 1 && v.identity[1][0] == 'A');
    char bytes[256];
    litryn_source_edit edit = {.insert_length = 9};
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 0, "T",
                                              1, bytes, sizeof(bytes), &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 0,
                                              "a\x01", 2, bytes, sizeof(bytes),
                                              &edit) == LITRYN_ERROR_INVALID_ARGUMENT);

    /* A paper that is no colour, `paper` itself, and a slug that is no decimal refuse; an
     * unchanged paper and no slug to remove are no edit. */
    static const struct
    {
        unsigned field;
        const char *value;
    } boxes[] = {{7, "nosuch"}, {7, "paper"}, {7, "t"}, {8, "1in"}, {8, "-1"}, {8, ".5"}};

    for (size_t i = 0; i < sizeof(boxes) / sizeof(*boxes); ++i)
        CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1,
                                                  boxes[i].field, boxes[i].value,
                                                  strlen(boxes[i].value), bytes, sizeof(bytes),
                                                  &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 8, "",
                                              0, bytes, sizeof(bytes), &edit) == LITRYN_OK &&
          !edit.insert_length && !edit.delete_length);
    /* A grid of zero, a leading point, seven decimals, an exponent and nothing refuse. */
    static const char *const grids[] = {"0", ".5", "1.1234567", "1e3", ""};
    for (size_t i = 0; i < sizeof(grids) / sizeof(*grids); ++i)
        CHECK(litryn_publishing_document_identity(r.result, f.source, (litryn_source_id){91}, 1, 5,
                                                  grids[i], strlen(grids[i]), bytes, sizeof(bytes),
                                                  &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    {
        /* An unchanged grid is no edit. */
        const char gridded[] = "\\document(baseline-grid:12pt)\n\\paginate(t){A}\n";
        fixture g = {0};
        litryn_publishing_report gr = {0};
        CHECK(prepare(&g, gridded));
        CHECK(build_named_files(&g, gridded, &gr) && gr.result);
        litryn_source_edit same = {.insert_length = 9};
        CHECK(litryn_publishing_document_identity(gr.result, g.source, (litryn_source_id){91}, 1, 5,
                                                  "12", 2, bytes, sizeof(bytes),
                                                  &same) == LITRYN_OK &&
              !same.insert_length && !same.delete_length);
        litryn_publishing_report_destroy(&gr);
        destroy(&g);
    }
    CHECK(outcome("\\document(title:\"A\",title:\"B\")\n", LITRYN_PUBLISHING_STRUCTURE));
    {
        const char empty[] = "\\document(title:\"\",keywords:[])\n\\paginate(t){A}\n";
        fixture e = {0};
        litryn_publishing_report er = {0};
        CHECK(prepare(&e, empty));
        CHECK(build_named_files(&e, empty, &er) && er.result);
        litryn_publishing_view ev;
        CHECK(litryn_publishing_get(er.result, &ev) == LITRYN_OK);
        CHECK(!ev.identity_length[0] && !ev.identity_length[3]);
        /* A field has no length limit: a description of 5000 bytes, every tenth a quote that
         * is escaped, is written whole; the caller's room too small for it refuses. */
        static char longest[5000];
        for (size_t i = 0; i < sizeof(longest); ++i)
        {
            longest[i] = i % 10 == 9 ? '"' : 'a';
        }
        static char out[8192];
        litryn_source_edit written;
        CHECK(litryn_publishing_document_identity(er.result, e.source, (litryn_source_id){91}, 1, 2,
                                                  longest, sizeof(longest), out, sizeof(out),
                                                  &written) == LITRYN_OK &&
              written.insert_length > sizeof(longest) + 500);
        char small[16] = "untouched";
        CHECK(litryn_publishing_document_identity(er.result, e.source, (litryn_source_id){91}, 1, 2,
                                                  longest, sizeof(longest), small, sizeof(small),
                                                  &written) != LITRYN_OK);
        litryn_publishing_report_destroy(&er);
        destroy(&e);
    }
    puts("PASS document identity: read into the graph, written one field at a time");
    return true;
}

/* Direct ownership and a complete symbol scan are independent of unused-style warnings. */
static bool delete_style_ownership(void)
{
    static const char *const kept[] = {"\n", "\r", "\r\n", " -- trailing\n", "   \n"};
    static const char line[] = "\\style(quiet, italic: true)";
    for (size_t i = 0; i < sizeof(kept) / sizeof(*kept); ++i)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source),
                       "%s%s\\style(loud, for: \\heading, italic:true)\n"
                       "\\style(plain, italic:false)\n\\paginate(t){\\format(plain){Body.}}",
                       line, kept[i]) > 0);
        fixture f = {0};
        CHECK(prepare(&f, source));
        litryn_publishing_report r = {0};
        const litryn_source_id id = {91};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, id, f.authored,
                                                NULL, NULL, &r) == LITRYN_OK &&
              r.outcome == LITRYN_PUBLISHING_READY);
        litryn_source_edit edit = {.start = 999};
        CHECK(litryn_publishing_delete_style(r.result, f.source, id, 1, "plain", &edit) !=
                  LITRYN_OK &&
              litryn_publishing_delete_style(r.result, f.source, id, 1, "loud", &edit) !=
                  LITRYN_OK &&
              litryn_publishing_delete_style(r.result, f.source, id, 2, "quiet", &edit) !=
                  LITRYN_OK &&
              litryn_publishing_delete_style(r.result, f.source, (litryn_source_id){92}, 1, "quiet",
                                             &edit) != LITRYN_OK &&
              edit.start == 999);
        CHECK(litryn_publishing_delete_style(r.result, f.source, id, 1, "quiet", &edit) ==
                  LITRYN_OK &&
              !edit.start && !edit.insert_length &&
              edit.delete_length == strlen(line) + (i < 3 ? strlen(kept[i]) : 0));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    return true;
}

static bool duplicate_style_limits(void)
{
    static const char source[] = "\\style(tint, italic: true)\r\n"
                                 "\\style(tint-2, font-size:12pt)\r\n"
                                 "\\style(tint-03, font-size:12pt)\r\n"
                                 "\\style(tint-3333333333333333333333333333, font-size:12pt)\r\n"
                                 "\\style(tint-4, font-size:12pt)\r\n"
                                 "\\paginate(t){A}\r\n";
    static const char copy[] = "\\style(tint-3, italic: true)\r\n";
    fixture f = {0};
    CHECK(prepare(&f, source));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    const litryn_source_id id = {91};
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), f.source, id, f.authored,
                                            NULL, NULL, &r) == LITRYN_OK &&
          r.outcome == LITRYN_PUBLISHING_READY);
    char bytes[sizeof(copy) - 1];
    litryn_source_edit edit = {.start = 999};
    memory.fail_on_attempt = memory.attempts + 1;
    CHECK(litryn_publishing_duplicate_style(r.result, f.source, id, 1, "tint", bytes, sizeof(bytes),
                                            &edit) == LITRYN_ERROR_OUT_OF_MEMORY &&
          edit.start == 999);
    memory.fail_on_attempt = 0;
    CHECK(litryn_publishing_duplicate_style(r.result, f.source, id, 2, "tint", bytes, sizeof(bytes),
                                            &edit) != LITRYN_OK &&
          edit.start == 999);
    for (size_t capacity = 0; capacity < sizeof(bytes); ++capacity)
    {
        memset(bytes, '!', sizeof(bytes));
        CHECK(litryn_publishing_duplicate_style(r.result, f.source, id, 1, "tint", bytes, capacity,
                                                &edit) == LITRYN_ERROR_LIMIT &&
              edit.start == 999);
        for (size_t i = 0; i < sizeof(bytes); ++i)
            CHECK(bytes[i] == '!');
    }
    CHECK(litryn_publishing_duplicate_style(r.result, f.source, id, 1, "tint", bytes, sizeof(bytes),
                                            &edit) == LITRYN_OK &&
          !edit.start && !edit.delete_length && edit.insert_length == sizeof(bytes) &&
          !memcmp(edit.insert, copy, sizeof(bytes)));
    litryn_publishing_report_destroy(&r);
    CHECK(!memory.live_count && !memory.metadata_error);
    destroy(&f);
    return true;
}

/* The printer only touches fresh declarations. Both spellings reparse under the
 * same grammar, retain the source's CRLF and fail atomically at every byte cap. */
static bool generated_formatting(void)
{
    const char source[] = "\357\273\277-- retained\r\n"
                          "\\style(basic,font-size:12pt)\n"
                          "\\document(style:basic)\r\n"
                          "\\story(body,through:[]){\\block(composer:line){A}}\r\n"
                          "-- kept\r\n";
    for (unsigned format = 0; format < 2; ++format)
        for (unsigned recipe = 0; recipe < 3; ++recipe)
        {
            fixture f = {0};
            CHECK(prepare(&f, source));
            litryn_publishing_report r = {0};
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                    (litryn_source_id){91}, f.authored, NULL, NULL,
                                                    &r) == LITRYN_OK &&
                  r.result);
            char bytes[2048];
            litryn_source_edit edit;
            /* Every value with composition options, the size alone, or nothing. */
            const litryn_quantity_length inch = {.absolute = {1, 6, false}, .em = {0, 1, false}};
            const litryn_publishing_style_values values = {
                .written = recipe == 0   ? (1u << LITRYN_PUBLISHING_STYLE_VALUE_COUNT) - 1
                           : recipe == 1 ? 1u << LITRYN_PUBLISHING_STYLE_SIZE
                                         : 0,
                .size = inch,
                .leading = inch,
                .space_before = inch,
                .space_after = inch,
                .weight = 700,
                .orphans = 2,
                .widows = 2,
                .language = (const unsigned char *)"en-us",
                .language_length = 5,
                .composition = recipe == 0 ? "align:justify" : NULL};
            litryn_result result = litryn_publishing_create_style(
                r.result, f.source, (litryn_source_id){91}, 1, "body", &values, bytes,
                sizeof(bytes), &edit, format != 0);
            CHECK(result == LITRYN_OK && edit.insert_length < sizeof(bytes));
            const size_t length = edit.insert_length;
            bytes[length] = 0;
            CHECK(holds(bytes, recipe == 2 ? "body" : format ? "(body," : "(\r\n  body,\r\n"));
            CHECK(!strstr(bytes, "\n\n"));
            for (size_t i = 0; i < length; ++i)
                CHECK(bytes[i] != '\n' || (i && bytes[i - 1] == '\r'));
            CHECK(readable_apply(&f, &edit, 1, "-- kept\r\n", NULL));
            litryn_publishing_report_destroy(&r);
            destroy(&f);
            CHECK(prepare(&f, source));
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                    (litryn_source_id){91}, f.authored, NULL, NULL,
                                                    &r) == LITRYN_OK &&
                  r.result);
            for (size_t capacity = 0; capacity < length; ++capacity)
            {
                memset(bytes, '!', sizeof(bytes));
                edit = (litryn_source_edit){.start = 999};
                result = litryn_publishing_create_style(r.result, f.source, (litryn_source_id){91},
                                                        1, "body", &values, bytes, capacity, &edit,
                                                        format != 0);
                CHECK(result == LITRYN_ERROR_LIMIT && edit.start == 999);
                for (size_t i = 0; i < sizeof(bytes); ++i)
                    CHECK(bytes[i] == '!');
            }
            litryn_publishing_report_destroy(&r);
            destroy(&f);
        }
    puts("PASS readable/compact generated records: cold reparse, CRLF, all output-cap refusals");
    return true;
}

/* The composer is a composition field (test_document_config resolves its cascade): the graph
 * builds a style, a document style and a wrapper that set it, and a text owner has no composer
 * option of its own. */
static bool composer_cascade(void)
{
    static const char text[] = "\\style(basic,composer:line)\n"
                               "\\document(style:basic)\n"
                               "\\style(wide,composer:paragraph)\n"
                               "\\style(plain,leading:14pt)\n"
                               "\\paginate(from-document){a}\n"
                               "\\paginate(from-style){\\block(wide){b}}\n"
                               "\\paginate(from-chainless){\\block(plain){c}}\n"
                               "\\paginate(own){\\block(wide,composer:line){d}}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report r = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(r.result, &view) == LITRYN_OK);
    CHECK(!view.stories[0].text_block.length && view.stories[3].text_block.length &&
          !view.styles[0].paragraph.specified);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* A text owner has no composer of its own (an unknown composer is refused as composition is
     * read, VALUE_MATRIX). */
    static const char *const refused[] = {
        "\\story(s,through:[],composer:line){a}\n",
        "\\paginate(s,composer:line){a}\n",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(prepare(&f, refused[i]));
        r = (litryn_publishing_report){0};
        CHECK(built(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                      (litryn_source_id){91}, f.authored, NULL,
                                                      NULL, &r),
                    &r) == LITRYN_OK &&
              r.outcome != LITRYN_PUBLISHING_READY);
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    /* A style needs no empty record to name a base or set only placement. */
    static const char lean[] = "\\style(base,font-size:9pt)\n"
                               "\\style(child,base:base)\n"
                               "\\story(s,through:[]){\\block(child){a}}\n";
    CHECK(prepare(&f, lean));
    r = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    return true;
}

/* `for:` selectors (LANGUAGE §6): read from the declaration's selector, unnamed styles get an
 * id no source can spell, and the matcher orders by specificity, then later declarations. */
static bool style_selectors(void)
{
    fixture f = {0};
    CHECK(prepare(&f, "\\style(for: \\heading, font-size: 20pt)\n"
                      "\\style(two, for: \\heading(level: 2), italic: true)\n"
                      "\\style(for: \\heading(level: 2), font-weight: 700)\n"
                      "\\style(for: \\list(kind: numbered, level: 2), leading: 12pt)\n"
                      "\\style(body, font-size: 11pt)\n"
                      "\\paginate(s){Text.}\n"));
    litryn_publishing_report r;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &r) == LITRYN_OK &&
          r.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(r.result, &view) == LITRYN_OK && view.style_count == 5);
    CHECK(!strcmp(view.styles[0].id, "#0") && !strcmp(view.styles[0].for_command, "heading") &&
          view.styles[0].specificity == 0 && view.styles[0].for_level == 0);
    CHECK(!strcmp(view.styles[1].id, "two") && view.styles[1].for_level == 2 &&
          view.styles[1].specificity == 1);
    CHECK(!strcmp(view.styles[3].for_kind, "numbered") && view.styles[3].for_level == 2 &&
          view.styles[3].specificity == 2);
    CHECK(!view.styles[4].for_command[0]);
    /* A selector is never an element: with no heading in the story there is no entry at all. */
    const litryn_semantic_index *semantics = litryn_publishing_semantics(r.result);
    CHECK(semantics && !litryn_semantic_count(semantics) &&
          !litryn_semantic_issue_count(semantics));
    size_t found[8], count;
    CHECK(litryn_publishing_for_styles(r.result, "heading", 2, "", found, 8, &count) == LITRYN_OK &&
          count == 3 && found[0] == 2 && found[1] == 1 && found[2] == 0);
    CHECK(litryn_publishing_for_styles(r.result, "heading", 1, "", found, 8, &count) == LITRYN_OK &&
          count == 1 && found[0] == 0);
    CHECK(litryn_publishing_for_styles(r.result, "list", 2, "bulleted", found, 8, &count) ==
              LITRYN_OK &&
          count == 0);
    CHECK(litryn_publishing_for_styles(r.result, "list", 2, "numbered", found, 8, &count) ==
              LITRYN_OK &&
          count == 1 && found[0] == 3);
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    static const char *const refused[] = {
        "\\style(for: \\page, font-size: 9pt)\n",
        "\\style(for: \\heading(kind: x), font-size: 9pt)\n",
        "\\style(font-size: 9pt)\n",
        "\\style(for: \\heading(level: 7), font-size: 9pt)\n",
        "\\style(for: \\caption(level: 1))\n",
        "\\style(for: \\figure(kind: plate), font-size: 9pt)\n",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        CHECK(prepare(&f, refused[i]));
        r = (litryn_publishing_report){0};
        CHECK(built(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                      (litryn_source_id){91}, f.authored, NULL,
                                                      NULL, &r),
                    &r) == LITRYN_OK &&
              !r.result && r.hint != LITRYN_PUBLISHING_HINT_NONE);
        destroy(&f);
    }
    puts("PASS for: selectors, unnamed style ids and the matcher's order");
    return true;
}

/* A frame's own text (LANGUAGE §5) is a story of its own, `@` and the frame's id: placed,
 * read at its page and editable, but with no declaration of its own for a list, options or more
 * frames, so no story names its frame and planners that need one refuse. */
static bool frame_own_text(void)
{
    const char text[] = "\\page(p,width:4in,height:4in){\n"
                        "  \\frame(f,x:1in,y:1in,width:2in,height:1in){Own words.}\n"
                        "  \\frame(g,x:1in,y:2.5in,width:2in,height:1in)\n"
                        "}\n"
                        "\\story(s,through:[g]){Listed.}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(report.result, &v) == LITRYN_OK);
    size_t own = SIZE_MAX;
    for (size_t i = 0; i < v.single_story_count; ++i)
        if (!strcmp(v.stories[i].id, "@f"))
            own = i;
    CHECK(own != SIZE_MAX && v.stories[own].own && v.stories[own].first_frame != SIZE_MAX &&
          litryn_publishing_frame_at(v.order, v.stories[own].first_frame).definition->story ==
              own &&
          !strcmp(litryn_publishing_frame_at(v.order, v.stories[own].first_frame).id, "f"));
    char bytes[512];
    litryn_source_edit edits[2];
    size_t edit_count = 0;
    CHECK(litryn_publishing_story_style(report.result, f.source, (litryn_source_id){91}, 1, "@f",
                                        "", bytes, sizeof(bytes), edits,
                                        &edit_count) == LITRYN_ERROR_INVALID_ARGUMENT);
    const char *const order[] = {"f"};
    litryn_publishing_thread_plan thread = {0};
    CHECK(litryn_publishing_thread(report.result, f.source, (litryn_source_id){91}, 1, "@f", order,
                                   1, bytes, sizeof(bytes),
                                   &thread) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_extend_plan extend = {0};
    CHECK(litryn_publishing_extend_thread(litryn_allocator_system(), report.result, f.source,
                                          (litryn_source_id){91}, 1, "f", 1, true,
                                          &extend) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_frame_create request = create_request();
    request.story = "@f";
    request.after = "f";
    litryn_publishing_frame_plan plan;
    CHECK(litryn_publishing_create_frame(report.result, f.source, (litryn_source_id){91}, 1,
                                         &request, bytes, sizeof(bytes), &plan,
                                         true) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Deleting the frame takes its text with it; the listed story is untouched. */
    CHECK(tree_apply(report.result, f.source, 1, LITRYN_PUBLISHING_TREE_DELETE, "f"));
    char after[512];
    const size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(after) && litryn_source_copy(f.source, 2, 0, length, after) == LITRYN_OK);
    after[length] = 0;
    CHECK(!strstr(after, "Own words") && strstr(after, "through:[g]){Listed.}") &&
          outcome(after, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    /* A frame with its own text is no story's: a list naming it is refused at the entry. */
    CHECK(refused_with_hint("\\page(p,width:2in,height:2in){\n"
                            "  \\frame(f,x:0in,y:0in,width:1in,height:1in){Own.}\n"
                            "}\n"
                            "\\story(s,through:[f]){Listed.}\n",
                            LITRYN_PUBLISHING_HINT_FRAME_OWNER, "f", "its own text"));
    /* In an artwork a frame always holds its own text: there it repeats with each use. */
    CHECK(refused_with_hint("\\artwork(a){\\frame(f,x:0in,y:0in,width:1in,height:1in)}\n"
                            "\\page(p,width:2in,height:2in,decorations:[a])\n",
                            LITRYN_PUBLISHING_HINT_ARTWORK_TEXT, "\\frame", "its own text"));
    puts("PASS a frame's own text: placed, refused in a list, no list edits");
    return true;
}

/* A generated page and frame have no authored range of their own.
 * Moving and growing the flow must change both locations without
 * modifying either occurrence. */
static bool occurrence_origins(void)
{
    const char *texts[] = {"\\paginate{Hello.}\n", "\\paginate(columns:1){Hello.}\n",
                           "\n\n\\paginate(columns: 1){Hello again.}\n"};
    fixture files[3] = {0};
    litryn_publishing_report reports[3] = {0};
    litryn_publishing_view views[3];
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(prepare(files + i, texts[i]));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), files[i].source,
                                                (litryn_source_id){91}, files[i].authored, NULL,
                                                NULL, reports + i) == LITRYN_OK &&
              reports[i].result);
        CHECK(litryn_publishing_get(reports[i].result, views + i) == LITRYN_OK &&
              views[i].page_count == 1 && views[i].frame_count == 1 &&
              views[i].sequence_count == 1);
    }
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(views[0].order, 0);
    const litryn_publishing_frame *frame = litryn_publishing_frame_at(views[0].order, 0).definition;
    CHECK(page->sequence == 0 && frame->generated && frame->sequence == 0 &&
          !page->own_origin.length && !frame->own_origin.length);
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_authored_origin p = litryn_publishing_page_origin(page, views[i].sequences);
        const litryn_authored_origin f = litryn_publishing_frame_origin(frame, views[i].sequences);
        const char *arguments = strchr(texts[i], '(');
        CHECK(p.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST);
        if (arguments)
        {
            CHECK(p.start == (size_t)(arguments - texts[i]) &&
                  p.length == (size_t)(strchr(arguments, ')') - arguments) + 1);
        }
        else
        {
            CHECK(!p.length && p.start == strlen("\\paginate"));
        }
        CHECK(p.start == f.start && p.length == f.length && p.source_entry == f.source_entry &&
              p.role == f.role && p.occurrence == f.occurrence);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_publishing_report_destroy(reports + i);
        destroy(files + i);
    }
    return true;
}

/* Numbering follows the prefix until a restart, even across a moved insertion.
 * A range may still supply its ids and labels after the old graph is gone. */
static bool numbering_ranges(void)
{
    const char text[] = "\\paginate(one,width:4in,height:5in,numbering:\"A-{n:i}\",start:3){"
                        "A.\n\n\\page(a){}\n\nB.}\n"
                        "\\page(mid,width:4in,height:5in)\n"
                        "\\paginate(two,width:4in,height:5in,start:10){After.}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    const unsigned steps[][3] = {{4, 1, 2}, {4, 1, 2}, {5, 2, 2}, {5, 5, 2}, {5, 2, 2}, {4, 1, 2}};
    litryn_publishing_report prior = {0};
    for (size_t step = 0; step < sizeof(steps) / sizeof(*steps); ++step)
    {
        const unsigned counts[] = {steps[step][0], steps[step][2]};
        const litryn_publishing_occurrences at = {
            .counts = counts, .count = 2, .after = steps[step] + 1, .after_count = 1};
        const litryn_publishing_derivation from = {.last = prior.result, .verify = true};
        litryn_publishing_report now = {0}, cold = {0};
        CHECK(litryn_publishing_build_values(litryn_allocator_system(), f.source,
                                             (litryn_source_id){91}, f.authored, &at, NULL, NULL,
                                             NULL, &from, &now) == LITRYN_OK &&
              now.result);
        const litryn_driver_sequence *made = now.result->page_chunks;
        CHECK(litryn_driver_sequence_count(made) == (step == 3 ? 4u : 5u));
        if (step == 1)
        {
            CHECK(made == prior.result->page_chunks);
        }
        if (step == 2)
        {
            litryn_driver_chunk before, after;
            CHECK(litryn_driver_sequence_chunk(prior.result->page_chunks, 4, &before) ==
                      LITRYN_OK &&
                  litryn_driver_sequence_chunk(made, 4, &after) == LITRYN_OK && before.record &&
                  before.record == after.record && after.base[0] == before.base[0] + 1);
        }
        litryn_publishing_report_destroy(&prior);
        CHECK(litryn_publishing_build_values(litryn_allocator_system(), f.source,
                                             (litryn_source_id){91}, f.authored, &at, NULL, NULL,
                                             NULL, NULL, &cold) == LITRYN_OK &&
              cold.result);
        litryn_publishing_view a, b;
        CHECK(litryn_publishing_get(now.result, &a) == LITRYN_OK &&
              litryn_publishing_get(cold.result, &b) == LITRYN_OK &&
              a.page_count == counts[0] + 4u && a.page_count == b.page_count);
        for (size_t i = 0; i < a.page_count; ++i)
        {
            const litryn_publishing_page_view p = litryn_publishing_page_at(a.order, i);
            const litryn_publishing_page_view q = litryn_publishing_page_at(b.order, i);
            CHECK(p.number == (i < counts[0] + 2u ? i + 3 : i - counts[0] + 8) &&
                  p.number == q.number && p.definition->label_style == q.definition->label_style &&
                  p.definition->label_prefix == q.definition->label_prefix && !strcmp(p.id, q.id) &&
                  !strcmp(p.label, q.label));
        }
        CHECK(!strcmp(litryn_publishing_page_at(a.order, 0).label, "A-iii") &&
              !strcmp(litryn_publishing_page_at(a.order, 0).id, "@one/1") &&
              !strcmp(litryn_publishing_page_at(a.order, a.page_count - 1).label, "11") &&
              !strcmp(litryn_publishing_page_at(a.order, a.page_count - 1).id, "@two/2"));
        litryn_publishing_report_destroy(&cold);
        prior = now;
    }
    litryn_publishing_report_destroy(&prior);
    destroy(&f);
    return true;
}

/* Compare random access and the frame cursor to independently walking the
 * resolved pages. Consecutive insertions share a boundary. End pages add none. */
static bool occurrence_positions(void)
{
    const char text[] = "\\page(front,width:4in,height:5in)\n"
                        "\\paginate(one,width:4in,height:5in){A.\n\n\\page(a){}\n\n"
                        "B.\n\n\\page(b){}\n\nC.\n\n\\page(c){}\n\nD.}\n"
                        "\\paginate(two,width:4in,height:5in){Before.\n\n\\page(d){}\n\nAfter.}\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    const unsigned counts[] = {17, 7};
    /* Breaks can coincide with an insertion or divide its two neighbouring
     * runs. A mark beyond this sizing pass must never hide the next flow's. */
    const litryn_publishing_page_mark marks[] = {
        {0, 1, LITRYN_PUBLISHING_PAGE_OPENED},  {0, 3, LITRYN_PUBLISHING_PAGE_OPENED},
        {0, 4, LITRYN_PUBLISHING_PAGE_OPENED},  {0, 5, LITRYN_PUBLISHING_PAGE_BLANK},
        {0, 18, LITRYN_PUBLISHING_PAGE_OPENED}, {1, 3, LITRYN_PUBLISHING_PAGE_BLANK},
        {1, 7, LITRYN_PUBLISHING_PAGE_OPENED}};
    for (unsigned marked = 0; marked < 2; ++marked)
    {
        size_t base_made = 0;
        for (unsigned i = 1; i <= counts[0]; ++i)
        {
            const unsigned after[] = {1, i, i, 3};
            const litryn_publishing_occurrences resolved = {
                .counts = counts,
                .count = 2,
                .after = after,
                .after_count = 4,
                .marks = marks,
                .mark_count = marked ? sizeof(marks) / sizeof(*marks) : 0};
            /* The sizing proof needs every supplied array, including the places
             * of written pages even when the flow counts still agree. */
            litryn_publishing_occurrences missing = resolved;
            missing.after = NULL;
            CHECK(!litryn_publishing_flows_equal(&missing, &resolved));
            missing = resolved;
            missing.counts = NULL;
            CHECK(!litryn_publishing_flows_equal(&resolved, &missing));
            missing = resolved;
            missing.marks = NULL;
            CHECK(litryn_publishing_flows_equal(&missing, &resolved) == !marked);
            litryn_publishing_report r = {0};
            const litryn_publishing_derivation from = {.verify = true};
            CHECK(litryn_publishing_build_values(litryn_allocator_system(), f.source,
                                                 (litryn_source_id){91}, f.authored, &resolved,
                                                 NULL, NULL, NULL, &from, &r) == LITRYN_OK &&
                  r.result);
            litryn_publishing_view v;
            CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.page_count == 29 &&
                  v.sequence_count == 2 && v.frame_count == 24 && v.generated_frame_count == 24);
            CHECK(v.layer_count == 24 && v.layer_row_count == 2);
            size_t boundary = 0;
            for (size_t t = 0; t < v.sequence_count; ++t)
            {
                const litryn_publishing_sequence *flow = v.sequences + t;
                unsigned offset = 0;
                size_t end = flow->first_page;
                unsigned previous = 0;
                for (size_t n = 0; n <= flow->boundary_count; ++n)
                {
                    const occurrence_range range =
                        litryn_publish_occurrence_range(r.result, flow, n);
                    CHECK(range.offset == offset && range.count);
                    const litryn_publishing_geometry_range geometry = litryn_publishing_geometry_at(
                        r.result, LITRYN_PUBLISHING_PAPER_GEOMETRY, range.page, &boundary);
                    CHECK(geometry.count == range.count && geometry.period == 1 &&
                          boundary == n + 1);
                    CHECK(range.page >= end &&
                          (!n || range.page != end || range.opening != previous));
                    previous = range.opening;
                    for (unsigned j = 0; j < range.count; ++j)
                    {
                        CHECK(range.page + j < v.page_count);
                        const litryn_publishing_page_view page_place =
                            litryn_publishing_page_at(v.order, range.page + j);
                        const litryn_publishing_page *page = page_place.definition;
                        CHECK(page->sequence == t && page_place.occurrence == offset + 1);
                        unsigned expected = 0;
                        for (size_t k = 0; k < resolved.mark_count; ++k)
                        {
                            if (marks[k].sequence == t &&
                                marks[k].occurrence == page_place.occurrence)
                            {
                                expected = marks[k].kind;
                            }
                        }
                        CHECK(page->opening == expected && range.opening == expected);
                        ++offset;
                    }
                    end = range.page + range.count;
                }
                CHECK(offset == counts[t]);
            }
            const bool extra =
                i != 1 && i != counts[0] && (!marked || (i != 2 && i != 4 && i != 5));
            CHECK(v.sequences[0].boundary_count == (marked ? 4u : 1u) + extra);
            CHECK(v.sequences[1].boundary_count == (marked ? 3u : 1u));
            if (i == 1)
            {
                base_made = r.work.made;
            }
            /* An interior insertion adds one boundary and one
             * definition with its range, regardless of the number of pages. */
            CHECK(r.work.made == base_made + 2u * extra);
            CHECK(v.insertion_count == 4 && v.sequences[0].first_insertion == 0 &&
                  v.sequences[0].insertion_count == 3 && v.sequences[1].first_insertion == 3 &&
                  v.sequences[1].insertion_count == 1);
            for (size_t k = 0; k < v.insertion_count; ++k)
            {
                const size_t page = v.insertions[k];
                CHECK(page < v.page_count &&
                      litryn_publishing_page_definition_at(v.order, page)->inserted ==
                          (k == 3 ? 2u : 1u));
                CHECK(litryn_publishing_page_at(v.order, page).id[0] == "abcd"[k] &&
                      !litryn_publishing_page_at(v.order, page).id[1]);
            }
            const litryn_publishing_frame *samples[2][LITRYN_PUBLISHING_SIDE_RIGHT + 1] = {0};
            unsigned seen[2] = {0};
            for (size_t j = 0; j < v.page_count; ++j)
            {
                const litryn_publishing_page_view position = litryn_publishing_page_at(v.order, j);
                CHECK(litryn_publish_page_index(r.result, position.id) == j);
                const size_t flow = position.definition->sequence;
                if (flow != SIZE_MAX)
                {
                    CHECK(flow < 2);
                    const unsigned k = ++seen[flow];
                    CHECK(k <= counts[flow] && position.occurrence == k);
                    CHECK(litryn_publish_occurrence_page(r.result, flow, k) == j);
                    CHECK(position.layer_count == 1 && position.first_layer == flow);
                    const litryn_publishing_layer layer = litryn_publishing_layer_at(&v, j, 0);
                    CHECK(layer.kind == LITRYN_PUBLISHING_LAYER_REGION &&
                          layer.object == v.sequences[flow].first_frame + k - 1);
                    const size_t frame = v.sequences[flow].first_frame + k - 1;
                    CHECK(frame < v.frame_count);
                    const litryn_publishing_frame_view body =
                        litryn_publishing_frame_at(v.order, frame);
                    CHECK(body.page == j && body.definition && body.definition->sequence == flow &&
                          body.occurrence == k);
                    CHECK(body.id == position.id);
                    CHECK(body.next == (k == counts[flow] ? SIZE_MAX : frame + 1));
                    CHECK(body.paint == layer.paint && body.non_printing == layer.non_printing);
                    CHECK(body.rule_box ==
                          (position.definition->opening == LITRYN_PUBLISHING_PAGE_BLANK
                               ? 0
                               : v.sequences[flow].rule_box));
                    const unsigned side = position.definition->side;
                    CHECK(side <= LITRYN_PUBLISHING_SIDE_RIGHT);
                    CHECK(!samples[flow][side] || samples[flow][side] == body.definition);
                    CHECK(samples[1 - flow][side] != body.definition);
                    samples[flow][side] = body.definition;
                }
            }
            CHECK(seen[0] == counts[0] && seen[1] == counts[1]);
            CHECK(litryn_publish_page_index(r.result, "") == SIZE_MAX);
            CHECK(litryn_publish_page_index(r.result, "@unknown/1") == SIZE_MAX);
            CHECK(litryn_publish_page_index(r.result, "@one/4294967297") == SIZE_MAX);
            CHECK(litryn_publish_page_index(r.result, "@one/01") == SIZE_MAX);
            CHECK(!litryn_publishing_page_at(v.order, v.page_count).definition);
            CHECK(!litryn_publishing_page_definition_at(v.order, v.page_count));
            litryn_publishing_report_destroy(&r);
        }
    }
    destroy(&f);
    return true;
}

/* A page written inside a paginate's text (LANGUAGE §4 rule 3) stands after the occurrence its
 * position falls on: `after`, as sizing resolves it, or after the flow's last occurrence. */
static bool written_pages(void)
{
    const char text[] = "\\paginate(text,width:4in,height:5in){Before.\n"
                        "\n"
                        "\\page(map){\\rectangle(x:1in,y:1in,width:1in,"
                        "height:1in,fill:(r:1,g:2,b:3))}\n"
                        "\n"
                        "After.}\n"
                        "\\page(back,width:4in,height:5in)\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    const unsigned counts[] = {3};
    for (unsigned after = 0; after <= 3; ++after)
    {
        const litryn_publishing_occurrences resolved = {
            .counts = counts, .count = 1, .after = &after, .after_count = 1};
        litryn_publishing_report r = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, &resolved, NULL,
                                                &r) == LITRYN_OK &&
              r.result);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.page_count == 5);
        const unsigned place = after ? after : 3;
        CHECK(v.sequences[0].boundary_count == (place < 3));
        CHECK(v.insertion_count == 1 && v.insertions[0] == place);
        CHECK(
            !strcmp(litryn_publishing_page_at(v.order, place).id, "map") &&
            litryn_publishing_page_definition_at(v.order, place)->inserted == 1 &&
            litryn_publishing_page_definition_at(v.order, place)->paper->width.absolute.numerator ==
                4 &&
            !strcmp(litryn_publishing_page_at(v.order, 4).id, "back"));
        /* Its paper is the paginate's unless it says otherwise; it is no root page to reorder. */
        const char *const order[] = {"back", "text"};
        litryn_publishing_page_plan plan = {0};
        CHECK(litryn_publishing_reorder_pages(litryn_allocator_system(), r.result, f.source,
                                              (litryn_source_id){91}, 1, order, 2,
                                              &plan) == LITRYN_OK);
        litryn_publishing_page_plan_destroy(&plan);
        litryn_publishing_report_destroy(&r);
    }
    destroy(&f);
    /* Written anywhere but a paginate's own text, it is no command of that text. */
    CHECK(outcome("\\story(s,through:[f]){A.\n\n\\page(x){}\n\nB.}\n"
                  "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2in,height:"
                  "2in)}\n",
                  LITRYN_PUBLISHING_READY));
    puts("PASS written pages: placed after the occurrence their position falls on");
    return true;
}

/* Whether `handle` names `count` lengths in `stops` equal to `expected`, field by field. */
static bool same_dash(const litryn_stop_table *stops, size_t handle,
                      const litryn_quantity_length *expected, size_t count)
{
    const litryn_quantity_length *dash = NULL;
    size_t n = 0;
    if (!litryn_stop_table_dash(stops, handle, &dash, &n) || n != count)
    {
        return false;
    }
    for (size_t k = 0; k < n; ++k)
    {
        const litryn_quantity_rational *a = &dash[k].absolute, *b = &expected[k].absolute;
        if (a->numerator != b->numerator || a->denominator != b->denominator ||
            a->negative != b->negative || dash[k].em.numerator != expected[k].em.numerator)
        {
            return false;
        }
    }
    return true;
}

/* A line's `dash` names a list (LANGUAGE §12 "Names"): a `\\let` list, or a field of a record or
 * line holding one, read as the list written there, on a shape and in a `\\let` line alike; a name
 * holding a length is one dash alone, as `[gap]` is (LANGUAGE "Values"); a name holding neither,
 * or no such field, is refused as a wrong dash is. */
static bool named_dash(void)
{
    static const char lets[] = "\\let(pattern: [2pt, 1pt], kit: (dash: [2pt, 1pt], gap: 1pt), "
                               "pen: (paint: black, width: 1pt, dash: pattern), gap: 3pt, "
                               "loop: (dash: loop.dash, gap: 1pt))\n";
    static const char *const dashes[] = {"[2pt, 1pt]", "pattern", "kit.dash", "pen.dash"};
    /* 2pt then 1pt, each as an exact share of an inch. */
    const litryn_quantity_length expected[2] = {{.absolute = {1, 36, false}, .em = {0, 1, false}},
                                                {.absolute = {1, 72, false}, .em = {0, 1, false}}};
    for (size_t i = 0; i < sizeof(dashes) / sizeof(*dashes); ++i)
    {
        char text[1024];
        CHECK(snprintf(text, sizeof(text),
                       "%s\\page(p, width: 3in, height: 3in){\\line(x: 0in, y: 1in, to: (x: 2in, "
                       "y: 0in), stroke: (paint: black, width: 1pt, dash: %s))}\n",
                       lets, dashes[i]) > 0);
        fixture f = {0};
        CHECK(prepare(&f, text));
        litryn_publishing_report r = {0};
        CHECK(build_named_files(&f, text, &r));
        if (r.outcome != LITRYN_PUBLISHING_READY)
        {
            fprintf(stderr, "dash %s: outcome %u hint %u at %zu\n", dashes[i], (unsigned)r.outcome,
                    (unsigned)r.hint, r.origin.start);
        }
        CHECK(r.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(r.result, &view) == LITRYN_OK && view.graphic_count == 1);
        const litryn_line_value line = GRAPHIC_PARTS(view, &view.graphics[0]).line->line;
        CHECK(line.dash_count == 2 && same_dash(view.stops, line.dash, expected, 2));
        /* The `\\let` line `pen` names the list too. */
        bool pen = false;
        for (size_t k = 0; k < view.value_count; ++k)
        {
            if (!strcmp(view.values[k].id, "pen"))
            {
                pen = view.values[k].kind == LITRYN_PUBLISHING_VALUE_LINE &&
                      view.values[k].line.dash_count == 2 && view.values[k].line.dash == line.dash;
            }
        }
        CHECK(pen);
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    static const char *const lengths[] = {"gap", "kit.gap", "[gap]"};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(*lengths); ++i)
    {
        char text[1024];
        CHECK(snprintf(text, sizeof(text),
                       "%s\\page(p, width: 3in, height: 3in){\\line(x: 0in, y: 1in, to: (x: 2in, "
                       "y: 0in), stroke: (paint: black, width: 1pt, dash: %s))}\n",
                       lets, lengths[i]) > 0);
        fixture f = {0};
        CHECK(prepare(&f, text));
        litryn_publishing_report r = {0};
        CHECK(build_named_files(&f, text, &r) && r.outcome == LITRYN_PUBLISHING_READY && r.result);
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    static const char *const refused[] = {"kit.none", "nothing", "loop.dash"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        char text[1024];
        CHECK(snprintf(text, sizeof(text),
                       "%s\\page(p, width: 3in, height: 3in){\\line(x: 0in, y: 1in, to: (x: 2in, "
                       "y: 0in), stroke: (paint: black, width: 1pt, dash: %s))}\n",
                       lets, refused[i]) > 0);
        fixture f = {0};
        CHECK(prepare(&f, text));
        litryn_publishing_report r = {0};
        CHECK(build_named_files(&f, text, &r) && r.outcome != LITRYN_PUBLISHING_READY && !r.result);
        /* Located at the dash's line, where a written wrong dash is; a field naming itself at the
         * \\let that loops. */
        if (r.origin.start <= strlen(lets))
        {
            fprintf(stderr, "dash %s refused at %zu\n", refused[i], r.origin.start);
        }
        CHECK(i == 2 || r.origin.start > strlen(lets));
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS a line's dash names a list, a record's field or a line's");
    return true;
}

/* A graphic or image needs no id (LANGUAGE §3): each is `#N` of its revision, two without
 * one are never one, a new one is written with none, and `#N` of another kind names nothing. */
#define UNNAMED_PAGE "\\page(p1,width:8in,height:10in){\n"
#define UNNAMED_IMAGE(x) "\\image(\"images/a.png\",x:" x ",y:1in,width:1in)\n"
#define UNNAMED_RECT(x) "\\rectangle(x:" x ",y:5in,width:1in,height:1in,fill:(r:1,g:2,b:3))\n"
#define UNNAMED_TEXT(a, b, c, d) \
    "\\let(rust:(r:180,g:80,b:40))\n" UNNAMED_PAGE UNNAMED_IMAGE(a) UNNAMED_IMAGE(b) \
        UNNAMED_RECT(c) UNNAMED_RECT(d) "}\n"

static bool unnamed_leaves(void)
{
    const char text[] = UNNAMED_TEXT("1in", "3in", "1in", "3in");
    fixture f = {0};
    litryn_publishing_report r = {0};
    CHECK(prepare(&f, text));
    CHECK(build_named_files(&f, text, &r) && r.result);
    litryn_publishing_view v;
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.image_count == 2 &&
          v.graphic_count == 2);
    CHECK(!v.images[0].id[0] && !v.images[1].id[0] && !v.graphics[0].id[0] && !v.graphics[1].id[0]);
    CHECK(v.images[0].node == 0 && v.images[1].node == 1 && v.graphics[0].node == 2 &&
          v.graphics[1].node == 3);
    char bytes[2048];
    /* The second image moves by its node; the first, with no id either, stays. */
    litryn_publishing_image image = v.images[1];
    image.id = "#1";
    image.page_id = "p1";
    image.lengths[0].absolute.numerator = 5;
    litryn_publishing_image_plan images = {0};
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_UPDATE, &image, bytes, sizeof(bytes),
                                       &images, true, LITRYN_FORM_EXACT) == LITRYN_OK &&
          images.count == 1);
    /* `#N` of a graphic, an empty key and a node past the end name no image; `#N` never creates. */
    static const char *const refused[] = {"#2", "", "#4", "photo"};
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_publishing_image other = image;
        other.id = refused[i];
        litryn_publishing_image_plan none = {.count = 99};
        CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                           LITRYN_PUBLISHING_IMAGE_UPDATE, &other, bytes,
                                           sizeof(bytes), &none, true,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
              none.count == 99);
    }
    litryn_publishing_image_plan none = {.count = 99};
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_CREATE, &image, bytes, sizeof(bytes),
                                       &none, true,
                                       LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT &&
          none.count == 99);
    /* The second rectangle takes a named colour and a new width by its node alone. */
    litryn_source_edit color = {0};
    char color_bytes[64];
    CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, "#3",
                                          "rust", color_bytes, sizeof(color_bytes),
                                          &color) == LITRYN_OK);
    CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, "#1",
                                          "rust", color_bytes, sizeof(color_bytes),
                                          &color) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, "", "rust",
                                          color_bytes, sizeof(color_bytes),
                                          &color) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_publishing_graphic_paint(r.result, f.source, (litryn_source_id){91}, 1, "#3",
                                          "rust", color_bytes, sizeof(color_bytes),
                                          &color) == LITRYN_OK);
    litryn_publishing_graphic graphic = v.graphics[1];
    graphic.id = "#3";
    graphic.page_id = "p1";
    graphic.lengths[2].absolute.numerator = 2;
    litryn_publishing_graphic_plan graphics = {0};
    char graphic_bytes[512];
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &graphic, graphic_bytes,
                                         sizeof(graphic_bytes), &graphics, true,
                                         LITRYN_FORM_EXACT) == LITRYN_OK &&
          graphics.count == 1);
    litryn_source_edit all[3] = {images.edits[0], graphics.edits[0], color};
    CHECK(litryn_source_apply(f.source, 1, all, 3) == LITRYN_OK);
    static const char edited[] = "\\let(rust:(r:180,g:80,b:40))\n" UNNAMED_PAGE UNNAMED_IMAGE("1in")
        UNNAMED_IMAGE("5in") UNNAMED_RECT("1in") "\\rectangle(x:3in,y:5in,width:2in,height:1in,"
                                                 "fill:rust)\n}\n";
    char actual[1024] = {0};
    CHECK(litryn_source_length(f.source) < sizeof(actual) &&
          litryn_source_copy(f.source, 2, 0, litryn_source_length(f.source), actual) == LITRYN_OK);
    if (strcmp(actual, edited))
    {
        fprintf(stderr, "edited:\n%s\nexpected:\n%s\n", actual, edited);
    }
    CHECK(same(actual, edited));
    CHECK(outcome(edited, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* A new image and a new graphic have no id. */
    const char empty[] = UNNAMED_PAGE "}\n";
    CHECK(prepare(&f, empty));
    CHECK(build_named_files(&f, empty, &r) && r.result);
    image = image_request();
    image.id = "";
    images = (litryn_publishing_image_plan){0};
    CHECK(litryn_publishing_image_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                       LITRYN_PUBLISHING_IMAGE_CREATE, &image, bytes, sizeof(bytes),
                                       &images, false, LITRYN_FORM_EXACT) == LITRYN_OK &&
          images.count == 1);
    graphic = graphic_request();
    graphic.id = "";
    graphics = (litryn_publishing_graphic_plan){0};
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &graphic, graphic_bytes,
                                         sizeof(graphic_bytes), &graphics, false,
                                         LITRYN_FORM_EXACT) == LITRYN_OK &&
          graphics.count == 1);
    CHECK(images.edits[0].insert_length < 1024 && graphics.edits[0].insert_length < 512);
    char created[1024];
    memcpy(created, images.edits[0].insert, images.edits[0].insert_length);
    created[images.edits[0].insert_length] = 0;
    CHECK(holds(created, "\\image(\n    \"" REQUEST_FILE "\",\n    x: 72pt, y: 72pt,") &&
          !strstr(created, "id:"));
    memcpy(created, graphics.edits[0].insert, graphics.edits[0].insert_length);
    created[graphics.edits[0].insert_length] = 0;
    CHECK(holds(created, "\\line(\n    x: 72pt, y: 72pt, to: (x: -72pt, y: 72pt),\n    stroke: "
                         "(width: 72pt)\n") &&
          !strstr(created, "id:"));
    CHECK(litryn_publishing_graphic_edit(r.result, f.source, (litryn_source_id){91}, 1,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &graphic, graphic_bytes,
                                         sizeof(graphic_bytes), &graphics, true,
                                         LITRYN_FORM_EXACT) == LITRYN_OK &&
          graphics.count == 1 && graphics.edits[0].insert_length < 512);
    memcpy(created, graphics.edits[0].insert, graphics.edits[0].insert_length);
    created[graphics.edits[0].insert_length] = 0;
    CHECK(holds(created, "\\line(x:72pt,y:72pt,to:(x:-72pt,y:72pt),stroke:(width:72pt))"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    /* A field reading a shared value belongs to its object by `#N` when it has no id. */
    const char shared[] =
        "\\let(side:1in)\n" UNNAMED_PAGE "\\group{\\rectangle(x:0in,y:0in,width:side,height:1in,"
        "fill:(r:1,g:2,b:3))}\n}\n";
    CHECK(prepare(&f, shared));
    CHECK(build_named_files(&f, shared, &r) && r.result);
    CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK && v.value_binding_count == 1 &&
          !strcmp(v.value_bindings[0].owner, "#1"));
    litryn_publishing_report_destroy(&r);
    destroy(&f);
    puts("PASS unnamed graphics and images: by node, distinct, created without an id");
    return true;
}

#undef UNNAMED_TEXT
#undef UNNAMED_RECT
#undef UNNAMED_IMAGE
#undef UNNAMED_PAGE

/* Every note contributes to semantic reading. Only the nested block's
 * style arguments contribute to the graph's name and warning walks. */
static bool graph_readers(void)
{
    size_t names = 0;
    for (size_t count = 4; count <= 400; count *= 10)
    {
        char text[32768];
        size_t n = (size_t)snprintf(text, sizeof(text),
                                    "\\style(b,leading:15pt)\n\\paginate(body){"
                                    "\\quote{\\block(b){Words.}}\n\n");
        for (size_t i = 0; i < count; ++i)
        {
            n += (size_t)snprintf(text + n, sizeof(text) - n,
                                  "Text\\footnote{Note.}\n\n\\blankline\n\n\\page-number\n\n");
        }
        CHECK(n + 2 < sizeof(text));
        memcpy(text + n, "}", 2);
        fixture f = {0};
        litryn_publishing_report report = {0};
        CHECK(prepare(&f, text) && build_named_files(&f, text, &report));
        CHECK(report.outcome == LITRYN_PUBLISHING_READY);
        size_t bodies = 0;
        const litryn_publishing_text_chunks *text_chunks =
            litryn_publishing_text_chunks_of(report.result, &bodies);
        CHECK(bodies == 1);
        size_t totals[LITRYN_DRIVER_SPACES];
        litryn_driver_sequence_totals(text_chunks->items, totals);
        if (!names)
        {
            names = totals[LITRYN_PUBLISH_TEXT_NODES];
        }
        CHECK(names && totals[LITRYN_PUBLISH_TEXT_NODES] == names);
        CHECK(totals[LITRYN_PUBLISH_TEXT_PARTS] == count + 1);
        const size_t items = litryn_driver_sequence_count(text_chunks->items);
        for (size_t space = 0; space < LITRYN_PUBLISH_TEXT_SPACES; ++space)
        {
            size_t next = litryn_publish_text_next(text_chunks, space, 0);
            for (size_t i = 0; i < items; ++i)
            {
                litryn_driver_chunk item;
                CHECK(litryn_driver_sequence_chunk(text_chunks->items, i, &item) == LITRYN_OK);
                if (item.count[space])
                {
                    CHECK(next == i);
                    next = litryn_publish_text_next(text_chunks, space, i + 1);
                }
            }
            CHECK(next == SIZE_MAX);
        }
        const litryn_semantic_index *index = litryn_publishing_semantics(report.result);
        litryn_semantic_index full;
        test_allocator_state memory = {0};
        const litryn_allocator allocator = test_allocator_make(&memory);
        CHECK(litryn_semantic_index_init(&full, allocator) == LITRYN_OK);
        litryn_semantic_request request = {
            .from = {.source = f.source, .id = {91}, .authored = f.authored},
            .stories = index->stories.data,
            .count = index->stories.length};
        CHECK(litryn_semantic_index_build(&full, &request) == LITRYN_OK);
        CHECK(litryn_semantic_count(index) == count && litryn_semantic_count(&full) == count &&
              index->calls == full.calls &&
              litryn_semantic_issue_count(index) == litryn_semantic_issue_count(&full));
        for (size_t i = 0; i < count; ++i)
        {
            const litryn_semantic_entry *actual = litryn_semantic_at(index, i);
            const litryn_semantic_entry *expected = litryn_semantic_at(&full, i);
            CHECK(actual->kind == expected->kind &&
                  litryn_authored_handle_equal(actual->node, expected->node) &&
                  !strcmp(label_of(index, actual), label_of(&full, expected)));
        }
        /* An index made from another's numbers, no edit stated between, shares its entries and
         * says nothing changed; one numbered from nothing states nothing against it. */
        request.last = full.numbers;
        request.spliced = true;
        litryn_semantic_index again;
        CHECK(litryn_semantic_index_init(&again, allocator) == LITRYN_OK &&
              litryn_semantic_index_build(&again, &request) == LITRYN_OK && !again.made);
        CHECK(!count || litryn_semantic_at(&again, 0) == litryn_semantic_at(&full, 0));
        litryn_semantic_changes changes;
        CHECK(litryn_semantic_changes_init(&changes, allocator) == LITRYN_OK);
        const size_t attempts = memory.attempts;
        CHECK(litryn_semantic_changes_state(&changes, &again, full.numbers, 83) == LITRYN_OK &&
              changes.stated && changes.since == 83 && !changes.changed.length &&
              !changes.listings && memory.attempts == attempts);
        CHECK(litryn_semantic_changes_state(&changes, index, full.numbers, 84) == LITRYN_OK &&
              !changes.stated);
        litryn_semantic_changes_destroy(&changes);
        litryn_semantic_index_destroy(&again);
        litryn_semantic_index_destroy(&full);
        CHECK(!memory.live_count && !memory.metadata_error);
        litryn_publishing_report_destroy(&report);
        destroy(&f);
    }
    return true;
}

/* Lua bodies contribute quoted style names without execution.
 * The same spelling in ordinary text has no such effect. */
static bool quoted_style_reads(void)
{
    const char *text = "\\lua{local key='helper'}\n"
                       "\\style(helper,leading:16pt)\n"
                       "\\style(incommand,leading:15pt)\n"
                       "\\style(unread,leading:14pt)\n"
                       "\\command(example){return \"incommand\"}\n"
                       "\\paginate(body){Text 'unread'.}\n";
    fixture f = {0};
    litryn_publishing_report report = {0};
    litryn_publishing_view v;
    CHECK(prepare(&f, text) && build_named_files(&f, text, &report));
    CHECK(report.outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(report.result, &v) == LITRYN_OK);
    size_t unused = 0;
    for (size_t i = 0; i < v.warning_count; ++i)
    {
        if (v.warnings[i].kind == LITRYN_PUBLISHING_WARNING_UNUSED_STYLE)
        {
            const size_t at = v.warnings[i].origin.start;
            CHECK(at >= (size_t)(strstr(text, "\\style(unread") - text) &&
                  at < (size_t)(strstr(text, "\\command") - text));
            ++unused;
        }
    }
    CHECK(unused == 1);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

enum
{
    REPEATED = 400,
    REPEATED_KINDS = 19,
    REPEATED_TEXT = 1 << 17
};

/* A mistake a document repeats: what stands before and after its number, and with `again` behind
 * the number a second time; what stands round all of them; its problem, which the first `right` of
 * them are not; and how often its document's graph is built. */
static const struct repeated_mistake
{
    const char *opens, *before, *after, *again, *closes;
    litryn_publishing_hint hint;
    size_t right, builds;
} repeated[REPEATED_KINDS] = {
    {"\\document(hyphenate-exceptions: (en-gb: [", "\"no hyphen ", "\", ", NULL,
     "\"tide-way\"]))\n", LITRYN_PUBLISHING_HINT_HYPHENATE_EXCEPTIONS, 0, 2},
    {"", "\\let(v", ": 1in / 0)\n", NULL, "", LITRYN_PUBLISHING_HINT_VALUE_TYPE, 0, 2},
    {"", "\\style(s", ", nosuch: 1)\n", NULL, "", LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, 0, 2},
    {"", "\\style(c", ", base: c", ")\n", "", LITRYN_PUBLISHING_HINT_STYLE_CYCLE, 0, 2},
    {"", "\\artwork(d", "){\\d", "}\n", "", LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE, 0, 2},
    {"\\page(shapes, width: 8in, height: 9in){\n", "\\rectangle(x: ", "pt, y: 1in, width: 1in)\n",
     NULL, "}\n", LITRYN_PUBLISHING_HINT_GRAPHIC_FORM, 0, 2},
    {"\\page(inks, width: 8in, height: 9in){\n", "\\ellipse(x: ",
     "pt, y: 0in, width: 1in, height: 1in,"
     " fill: (spot: \"Ink\", fallback: (c: 0%, m: nosuch, y: 0%, k: 0%)))\n",
     NULL, "}\n", LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, 0, 2},
    {"\\page(styled, width: 8in, height: 9in){\n",
     "\\frame(x: ", "pt, y: 1in, width: 1in, height: 1in, style: nosuch){Text.}\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN, 0, 2},
    {"\\page(named, width: 8in, height: 9in){\n",
     "\\frame(one, x: ", "pt, y: 1in, width: 1in, height: 1in){Text.}\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_ELEMENT_ID, 1, 2},
    {"\\page(words, width: 8in, height: 9in){\n", "Word ",
     ".\n\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_TREE_CHILD, 0, 2},
    {"\\artwork(dot, inputs: (size: 1in)){\\rectangle(width: size, height: size)}\n"
     "\\page(uses, width: 8in, height: 9in){\n",
     "\\dot(x: ", "pt, y: 1in, size: red)\n", NULL, "}\n", LITRYN_PUBLISHING_HINT_INPUT_FORM, 0, 2},
    {"\\artwork(box, inputs: (side: length)){\\rectangle(width: side, height: side)}\n"
     "\\page(boxes, width: 8in, height: 9in){\n",
     "\\box(x: ", "pt, y: 1in)\n", NULL, "}\n", LITRYN_PUBLISHING_HINT_INPUT_REQUIRED, 0, 2},
    {"\\paginate(blocks){\n", "\\block(start-indent: red){Text ", ".}\n\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, 0, 2},
    {"\\paginate(pictures){\n", "Text \\image(\"gone/", ".png\", width: 1in).\n\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_FILE_MISSING, 0, 2},
    {"\\paginate(drawn){\n", "Text ", " \\rectangle(width: 1in).\n\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_GRAPHIC_FORM, 0, 2},
    /* Spelled alike they are one picture, until one is none without what is wrong with it. */
    {"\\paginate(masked){\n", "Text ",
     " \\group(mask: nosuch){\\ellipse(width: 1in, height: 1in)}.\n\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, 0, 3},
    {"\\artwork(ring, inputs: (size: 1in)){\\ellipse(width: size, height: size)}\n"
     "\\paginate(rings){\n",
     "Text ", " \\ring(size: red).\n\n", NULL, "}\n", LITRYN_PUBLISHING_HINT_INPUT_FORM, 0, 3},
    {"\\page(cut, width: 8in, height: 9in){\n",
     "\\subtract(x: ", "pt, y: 0in){\\rectangle(width: 1in, height: 1in)\\gone}\n", NULL, "}\n",
     LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, 0, 3},
    /* Text behind the last declaration. */
    {"\\paginate(closed){Text.}\n\n", "Paragraph ", ".\n\n", NULL, "",
     LITRYN_PUBLISHING_HINT_ROOT_TEXT, 0, 2},
};

/* A document of `count` of each of the mistakes [first, first + kinds) and where each stands, the
 * end of the last of a kind behind them. */
typedef struct repeated_document
{
    char text[REPEATED_TEXT];
    size_t at[REPEATED_KINDS][REPEATED + 1];
} repeated_document;

static size_t repeated_write(repeated_document *d, size_t first, size_t kinds, size_t count)
{
    size_t n = 0;
    for (size_t k = first; k < first + kinds; ++k)
    {
        n += (size_t)snprintf(d->text + n, REPEATED_TEXT - n, "%s", repeated[k].opens);
        for (size_t i = 0; i < count; ++i)
        {
            d->at[k][i] = n;
            n += (size_t)snprintf(d->text + n, REPEATED_TEXT - n, "%s%zu%s", repeated[k].before, i,
                                  repeated[k].after);
            if (repeated[k].again)
            {
                n +=
                    (size_t)snprintf(d->text + n, REPEATED_TEXT - n, "%zu%s", i, repeated[k].again);
            }
        }
        d->at[k][count] = n;
        n += (size_t)snprintf(d->text + n, REPEATED_TEXT - n, "%s", repeated[k].closes);
    }
    return n;
}

/* Every mistake of such a document is told once, at its own place, those of one kind in the order
 * written, by a graph built `builds` times. */
static bool repeated_told(size_t first, size_t kinds, size_t count, size_t builds)
{
    static repeated_document d;
    CHECK(repeated_write(&d, first, kinds, count) < REPEATED_TEXT);
    fixture f = {0};
    litryn_library_bank *bank = NULL;
    litryn_publishing_report r = {0};
    litryn_publishing_view v;
    CHECK(prepare(&f, d.text));
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, bank,
                                            &r) == LITRYN_OK);
    if (r.outcome != LITRYN_PUBLISHING_READY)
    {
        fprintf(stderr, "%zu of the kinds from %zu: outcome %d hint %d at %zu: %.60s\n", count,
                first, (int)r.outcome, (int)r.hint, r.origin.start, d.text + r.origin.start);
    }
    CHECK(r.outcome == LITRYN_PUBLISHING_READY && litryn_publishing_get(r.result, &v) == LITRYN_OK);
    size_t wrong = 0;
    for (size_t k = first; k < first + kinds; ++k)
    {
        for (size_t i = 0; i < count; ++i)
        {
            size_t told = 0;
            for (size_t p = 0; p < v.problem_count; ++p)
            {
                const size_t at = v.problems[p].origin.start;
                told += v.problems[p].hint == repeated[k].hint && at >= d.at[k][i] &&
                        at < d.at[k][i + 1];
            }
            CHECK(told == (i >= repeated[k].right));
            wrong += told;
        }
    }
    CHECK(v.problem_count == wrong);
    for (size_t p = 1; kinds == 1 && p < v.problem_count; ++p)
    {
        CHECK(v.problems[p - 1].origin.start < v.problems[p].origin.start);
    }
    if (r.builds != builds)
    {
        fprintf(stderr, "mistakes %zu to %zu, %zu of each: built %zu times, not %zu\n", first,
                first + kinds - 1, count, r.builds, builds);
    }
    CHECK(r.builds == builds);
    litryn_publishing_report_destroy(&r);
    litryn_library_bank_destroy(bank);
    destroy(&f);
    return true;
}

/* A graph is built as often whether a mistake stands in its document twice or four hundred times:
 * one build finds them all, the next none. With mistakes of every kind it is built as often as
 * there are stages of a build that find one, and once more. Without memory for any of it nothing
 * is made and nothing kept. */
static bool repeated_mistakes(void)
{
    for (size_t k = 0; k < REPEATED_KINDS; ++k)
    {
        CHECK(repeated_told(k, 1, 2, repeated[k].builds) &&
              repeated_told(k, 1, REPEATED, repeated[k].builds));
    }
    CHECK(repeated_told(0, REPEATED_KINDS, 2, 18) && repeated_told(0, REPEATED_KINDS, 30, 18));
    static repeated_document d;
    fixture f = {0};
    CHECK(repeated_write(&d, 0, REPEATED_KINDS, 2) < REPEATED_TEXT && prepare(&f, d.text));
    test_allocator_state memory = {0};
    litryn_publishing_report r = {0};
    size_t attempts = 0;
    const size_t step = test_size_reduced() ? 31 : 5;
    for (size_t fail = 0; fail <= attempts; fail += fail ? step : 1)
    {
        const litryn_publishing_report sentinel = {.outcome = LITRYN_PUBLISHING_CYCLE};
        r = sentinel;
        memory.fail_on_attempt = fail ? memory.attempts + fail : 0;
        const size_t before = memory.attempts;
        CHECK(litryn_publishing_build_libraries(
                  test_allocator_make(&memory), f.source, (litryn_source_id){91}, f.authored, NULL,
                  NULL, &r) == (fail ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        if (!fail)
        {
            attempts = memory.attempts - before;
            CHECK(r.outcome == LITRYN_PUBLISHING_READY);
            litryn_publishing_report_destroy(&r);
        }
        CHECK(!fail || !memcmp(&r, &sentinel, sizeof(r)));
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    destroy(&f);
    puts("PASS mistakes a document repeats: each told once, in few builds, atomically");
    return true;
}

/* Documents where what one mistake leaves out decides whether something else is one. */
static const struct mistaken_document
{
    const char *text;
    size_t builds;

    struct
    {
        litryn_publishing_hint hint;
        const char *at; /* The words it is told at, where they stand first. */
    } told[6];
} mistaken[] = {
    /* A \\let goes out with every value it holds: the second style is alone with its name. */
    {"\\style(amber, font-size: 9pt)\n\\let(amber: 1in, ink: 2in)\n\\style(ink, font-size: 9pt)\n",
     2,
     {{LITRYN_PUBLISHING_HINT_DECLARATION_NAME, "amber: 1in"}}},
    /* A group no option composes any more is no picture of its own: the shape it holds is. */
    {"\\paginate(a){\\figure{\\group(rotation: red){\\rectangle(width: 1in)}\\caption{c}}}\n",
     2,
     {{LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, "red"},
      {LITRYN_PUBLISHING_HINT_GRAPHIC_FORM, "\\rectangle(width: 1in)"}}},
    /* An outline goes out with a part of it, and its use names nothing. */
    {"\\let(ring: \\subtract{\\rectangle(width: 2in)\\ellipse(width: 1in, height: 1in)})\n"
     "\\page(p, width: 3in, height: 3in){\\ring(x: 0in, y: 0in, fill: black)}\n",
     3,
     {{LITRYN_PUBLISHING_HINT_SHAPE_FORM, "\\rectangle(width: 2in)"},
      {LITRYN_PUBLISHING_HINT_TREE_CHILD, "\\ring(x: 0in, y: 0in, fill: black)"}}},
    /* A value names one that is out, a third that one, and a style the third. */
    {"\\let(first: 1in / 0, second: first * 2, third: second * 2)\n"
     "\\style(s, start-indent: third)\n\\paginate(p){\\block(s){Text.}}\n",
     3,
     {{LITRYN_PUBLISHING_HINT_VALUE_TYPE, "1in / 0"},
      {LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, "first * 2"},
      {LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, "second * 2"},
      {LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, "third)\n\\paginate"}}},
    /* Two styles built on each other, one of them with an option there is not. */
    {"\\style(a, base: b, nosuch: 1)\n\\style(b, base: a)\n\\paginate(p){\\block(a){Text.}}\n",
     3,
     {{LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "nosuch: 1"},
      {LITRYN_PUBLISHING_HINT_STYLE_CYCLE, "a)\n\\paginate"}}},
    /* The first of an id keeps it, whatever has it and however the later ones write it. */
    {"\\page(p, width: 3in, height: 3in){"
     "\\frame(p, x: 0in, y: 0in, width: 1in, height: 1in){One.}}\n"
     "\\page(id: p, width: 3in, height: 3in){}\n",
     2,
     {{LITRYN_PUBLISHING_HINT_ELEMENT_ID, "id: p"},
      {LITRYN_PUBLISHING_HINT_ELEMENT_ID, "p, x: 0in"}}},
    /* Of a use of an artwork first its second `x`, then that the other is no length. */
    {"\\artwork(dot, inputs: (size: 1in)){\\rectangle(width: size, height: size)}\n"
     "\\page(p, width: 3in, height: 3in){\\dot(x: 45deg, x: 1in, y: 0in, size: red)}\n",
     3,
     {{LITRYN_PUBLISHING_HINT_OPTION_TWICE, "x: 1in"},
      {LITRYN_PUBLISHING_HINT_INPUT_FORM, "red"},
      {LITRYN_PUBLISHING_HINT_VALUE_KIND, "45deg"}}},
    /* Three pictures spelled alike are one, told at the first written; that one going out with what
     * holds it leaves the others one. */
    {"\\paginate(a){\\rectangle(width: 1in, height: 1in, height: 2in)}\n"
     "\\paginate(b){\\rectangle(width: 1in, height: 1in, height: 2in)}\n"
     "\\page(p, width: 3in, height: 3in){"
     "\\nosuch{\\rectangle(width: 1in, height: 1in, height: 2in)}}\n",
     3,
     {{LITRYN_PUBLISHING_HINT_OPTION_TWICE, "height: 2in)}\n\\paginate"},
      {LITRYN_PUBLISHING_HINT_TREE_CHILD, "\\nosuch"}}},
    {"\\page(p, width: 3in, height: 3in){"
     "\\nosuch{\\rectangle(width: 1in, height: 1in, height: 2in)}}\n"
     "\\paginate(a){\\rectangle(width: 1in, height: 1in, height: 2in)}\n"
     "\\paginate(b){\\rectangle(width: 1in, height: 1in, height: 2in)}\n",
     4,
     {{LITRYN_PUBLISHING_HINT_OPTION_TWICE, "height: 2in)}}"},
      {LITRYN_PUBLISHING_HINT_OPTION_TWICE, "height: 2in)}\n\\paginate"}}},
    /* An artwork on every page without the input it asks for is told where it is named, once. */
    {"\\artwork(mark, inputs: (tone: color)){\\rectangle(width: 1in, height: 1in, fill: tone)}\n"
     "\\document(decorations: [mark])\n\\paginate(a){Text.}\n\\paginate(b){Text.}\n",
     2,
     {{LITRYN_PUBLISHING_HINT_INPUT_REQUIRED, "mark])"}}},
    /* A group in text without its mask composes nothing, so what it holds is no picture either. */
    {"\\paginate(a){Text \\group(mask: outer){\\group(mask: inner)"
     "{\\ellipse(width: 1in, height: 1in)}}.}\n",
     2,
     {{LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, "outer"}}},
};

/* Such a document's problems are told once each in this order, and nothing that is none. */
static bool mistakes_of_mistakes(void)
{
    for (size_t i = 0; i < sizeof(mistaken) / sizeof(*mistaken); ++i)
    {
        const char *text = mistaken[i].text;
        fixture f = {0};
        litryn_publishing_report r = {0};
        litryn_publishing_view v;
        CHECK(prepare(&f, text));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                                (litryn_source_id){91}, f.authored, NULL, NULL,
                                                &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_PUBLISHING_READY &&
              litryn_publishing_get(r.result, &v) == LITRYN_OK);
        size_t told = 0;
        while (told < 6 && mistaken[i].told[told].at)
        {
            ++told;
        }
        bool as_told = v.problem_count == told && r.builds == mistaken[i].builds;
        for (size_t p = 0; as_told && p < told; ++p)
        {
            as_told =
                v.problems[p].hint == mistaken[i].told[p].hint &&
                v.problems[p].origin.start == (size_t)(strstr(text, mistaken[i].told[p].at) - text);
        }
        for (size_t p = 0; !as_told && p < v.problem_count; ++p)
        {
            fprintf(stderr, "%s  built %zu times: %d at %.*s\n", text, r.builds,
                    (int)v.problems[p].hint, (int)v.problems[p].origin.length,
                    text + v.problems[p].origin.start);
        }
        CHECK(as_told);
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS a mistake that is one only without what another leaves out, or only with it");
    return true;
}

int main(void)
{
    if (!quoted_style_reads() || !repeated_mistakes() || !mistakes_of_mistakes() ||
        !graph_readers() || !refusals_name_their_problem() || !opentype_style_plans() ||
        !tracking_style_plans() || !transform_style_plans() || !overprint_style_plans() ||
        !text_stroke_style_plans() || !math_font_style_plans() || !graphic_paint_plans() ||
        !fill_none_plans() || !options_give_back() || !graphic_line_plans() || !box_edit_plans() ||
        !edge_edit_plans() || !corner_and_styled_plans() || !style_box_plans() ||
        !counter_style_plans() || !empty_body_warnings() || !off_page_warnings() ||
        !semantic_bounds() || !page_numbering_plans() || !margin_text_plans() ||
        !numbering_formats_whole() || !document_identity() || !many_non_printing_layers() ||
        !print_colour_plans() || !paper_and_margins() || !page_box_by_edge() || !written_pages() ||
        !numbering_ranges() || !occurrence_positions() || !occurrence_origins() ||
        !frame_own_text() || !delete_style_ownership() || !duplicate_style_limits() ||
        !generated_formatting() || !readable_declarations() ||
        !readable_furniture_and_resources() || !readable_mutations() || !readable_creation() ||
        !free_frame_names() || !long_frame_names() || !page_creation_restates_nothing() ||
        !extend_restates_nothing() || !sibling_order() || !language_admission() ||
        !subjects_first() || !flow_geometry() || !generated_rows() || !flow_edits() ||
        !idless_producer_edits() || !grown_frames() || !generated_page_objects() ||
        !composer_cascade())
    {
        return 1;
    }
    if (!image_declarations() || !image_mutations() || !image_natural_size() || !free_grips() ||
        !copy_image() || !image_update_and_refusal() || !unnamed_leaves() || !named_dash())
    {
        return 1;
    }
    if (!graphic_maximum_update() || !graphic_comments_and_deletion() || !graphic_mutations() ||
        !shared_object_admission(false) || !shared_object_admission(true) ||
        !graphic_declarations() || !decoration_mutations() || !placed_story() ||
        !nested_artwork_text() || !decoration_furniture() || !page_order() ||
        !text_style_size_boundary() || !text_style_refusals() || !style_selectors() ||
        !text_style_changes() || !paragraph_style_comment_refusal() || !paragraph_style_changes() ||
        !paragraph_styles() || !named_style_limits() || !story_style_edits() || !named_styles() ||
        !mutation_large_source() || !create_empty_frame() || !create_frame_beside_one_alone() ||
        !frame_records() || !delete_records() || !threading() || !thread_many_frames() ||
        !combined_geometry() || !suite())
    {
        return 1;
    }
    puts("PASS publishing declarations, exact geometry, stable refs, cycles, unplaced stories, "
         "source-only edits and allocation atomicity");
    return 0;
}
