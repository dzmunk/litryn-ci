/* What is wrong with a document, found without setting a page (app/document_problems.h). */
#include "command_fixture.h"
#include "document_problems.h"
#include "preview_policy.h"
#include "publication_compile.h"
#include <stdio.h>

/* A text, its graph, and the stories by which each text of it is evaluated once. */
typedef struct built
{
    fixture f;
    litryn_publishing_report graph;
    litryn_vector texts;
} built;

static built build(const char *text)
{
    built b;
    CHECK(create(&b.f, text, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), b.f.source, source_id,
                                            b.f.authored, NULL, NULL, &b.graph) == LITRYN_OK);
    CHECK(b.graph.result);
    CHECK(litryn_vector_init(&b.texts, litryn_allocator_system(), sizeof(size_t),
                             _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_document_texts(b.graph.result, &b.texts) == LITRYN_OK);
    return b;
}

static void leave(built *b)
{
    litryn_vector_destroy(&b->texts);
    litryn_publishing_report_destroy(&b->graph);
    destroy(&b->f);
}

/* Text that many pages or uses show is evaluated by the first copy alone, and what no page shows
 * not at all. */
static void each_text_once(void)
{
    static const char source[] =
        "\\artwork(card, inputs: (w: 3in)){\\frame(box, width: w, height: 1in){Card}}\n"
        "\\artwork(spare){\\frame(none, width: 1in, height: 1in){Spare}}\n"
        "\\page(p){\\card(w: 2in)\\card(y: 1in)\\card(y: 2in)}\n"
        "\\page(q){\\card()\\frame(own, width: 1in, height: 1in){Own}}\n"
        "\\paginate(body, header: {Head}){Body}\n";
    static const char *const wanted[] = {"Card", "Own", "Head", "Body"};
    built b = build(source);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(b.graph.result, &view) == LITRYN_OK);
    CHECK(view.story_count > sizeof(wanted) / sizeof(wanted[0]));
    CHECK(b.texts.length == sizeof(wanted) / sizeof(wanted[0]));
    const size_t *stories = b.texts.data;
    for (size_t i = 0; i < b.texts.length; ++i)
    {
        const size_t length = strlen(wanted[i]);
        size_t held = 0;
        for (size_t k = 0; k < b.texts.length; ++k)
        {
            const litryn_publishing_story_view story =
                litryn_publishing_story_at(b.graph.result, stories[k]);
            const litryn_authored_origin body = story.definition->text;
            const bool holds =
                body.length == length + 2 && !memcmp(source + body.start + 1, wanted[i], length);
            held += holds;
            CHECK(!holds || i ||
                  stories[k] == litryn_publishing_story_named(b.graph.result, "@p/card:1/box", 13));
        }
        CHECK(held == 1);
    }
    for (size_t at = 1;; ++at)
    {
        test_allocator_state state = {.fail_on_attempt = at};
        litryn_vector texts;
        CHECK(litryn_vector_init(&texts, test_allocator_make(&state), sizeof(size_t),
                                 _Alignof(size_t)) == LITRYN_OK);
        const litryn_result result = litryn_document_texts(b.graph.result, &texts);
        const size_t length = texts.length;
        litryn_vector_destroy(&texts);
        CHECK(!state.live_count && !state.metadata_error);
        if (result == LITRYN_OK)
        {
            CHECK(at > 1 && length == b.texts.length);
            break;
        }
        CHECK(result == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    leave(&b);
    puts("PASS each text of a document is evaluated once, whatever shows it");
}

typedef struct runs
{
    size_t count;
    litryn_authored_origin at[8];
} runs;

static litryn_result take_run(void *user, const litryn_document_problem *found)
{
    runs *r = user;
    CHECK(found->code ==
          LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MALFORMED_TEXT);
    CHECK(r->count < sizeof(r->at) / sizeof(r->at[0]));
    r->at[r->count++] = found->origin;
    return LITRYN_OK;
}

/* The runs `document` holds, with attempt `fail` at an allocation refused, 0 for none. */
static litryn_result no_text(const litryn_document_result *document, size_t fail, runs *out)
{
    test_allocator_state state = {.fail_on_attempt = fail};
    const litryn_result r =
        litryn_document_no_text(test_allocator_make(&state), document,
                                litryn_publication_projection_limits(), take_run, out);
    CHECK(!state.live_count && !state.metadata_error);
    CHECK(r == LITRYN_OK || (fail && r == LITRYN_ERROR_OUT_OF_MEMORY));
    return r;
}

/* Bytes that are no text are told where they are written, a run of them as one. */
static void bytes_that_are_no_text(void)
{
    static const char source[] =
        "\\paginate(body, header: {\\heading{One\x01}}){A\x02\x03\xff"
        "b \xc3\xa9.\n\n\\list(kind: numbered){\\item{\x04}\\item{Two}}}\n";
    static const char *const wanted[] = {"\x02\x03\xff", "\x04", "\x01"};
    built b = build(source);
    runs found = {0};
    for (size_t i = 0; i < b.texts.length; ++i)
    {
        const litryn_document_request policy = litryn_preview_policy(b.f.source, b.f.authored);
        const litryn_content_document_context document = {.source = b.f.source,
                                                          .authored = b.f.authored,
                                                          .source_id = source_id,
                                                          .publishing = b.graph.result,
                                                          .story =
                                                              ((const size_t *)b.texts.data)[i]};
        litryn_document_report report;
        runs unknown = {0};
        CHECK(litryn_document_text_problems(litryn_allocator_system(), &policy, &document, &report,
                                            take_run, &unknown) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_DOCUMENT_EVALUATED && !unknown.count);
        const size_t before = found.count;
        CHECK(no_text(report.result, 0, &found) == LITRYN_OK);
        runs again = {0};
        for (size_t at = 1; no_text(report.result, at, &again) != LITRYN_OK; ++at)
        {
            again.count = 0;
        }
        CHECK(again.count == found.count - before);
        litryn_document_evaluation_release(&report);
    }
    CHECK(found.count == sizeof(wanted) / sizeof(wanted[0]));
    for (size_t i = 0; i < found.count; ++i)
    {
        CHECK(found.at[i].start == (size_t)(strstr(source, wanted[i]) - source) &&
              found.at[i].length == strlen(wanted[i]));
    }
    leave(&b);
    puts("PASS bytes that are no text are told where they are written");
}

int main(void)
{
    each_text_once();
    bytes_that_are_no_text();
    return 0;
}
