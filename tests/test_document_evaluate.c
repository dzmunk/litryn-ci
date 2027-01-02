#include "authored_update.h"
#include "document_fixture.h"
#ifndef LITRYN_TEST_LINEBREAK
#define LITRYN_TEST_LINEBREAK 0
#endif
#if LITRYN_TEST_LINEBREAK
#include "paragraph_records.h"
#include "text_bytes.h"
#include "utf8.h"
#endif
#include "page_answers.h"
#include "problem_text.h"
#include "syntax_evidence.h"
#include "typography_basis.h"
#include "typography_build.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>

#include "document_examples.h"
#include "preamble_checks.h"
#include "semantic_labels.h"

static bool document_marks(const litryn_content_realization *realized)
{
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &v) == LITRYN_OK);
    for (size_t p = 0; p < v.paragraph_count; ++p)
        for (size_t i = 0; i < litryn_text_paragraph_get(&v, p).item_count; ++i)
        {
            const litryn_text_item item_value =
                litryn_text_item_get(&v, litryn_text_paragraph_get(&v, p).first_item + i);
            const litryn_text_item *item = &item_value;
            if (item->logical_length == 0)
                continue;
            litryn_typography_context context;
            CHECK(litryn_typography_get_context(v.typography, item->context, &context) ==
                  LITRYN_OK);
            CHECK(context.values->font_size.absolute.numerator == 1 &&
                  context.values->font_size.absolute.denominator == 6 &&
                  context.values->font_size.em.numerator == 0);
            const char *language;
            CHECK(litryn_typography_get_text(v.typography, context.values->language, &language) ==
                      LITRYN_OK &&
                  context.values->language.length == 5 && memcmp(language, "en-gb", 5) == 0);
            CHECK(context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
                  LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT);
            for (size_t j = 0; j < item->logical_length; ++j)
            {
                const size_t offset =
                    item->logical_start + j - litryn_text_paragraph_get(&v, p).logical_start;
                const bool bold = p == 2 || p == 3 || (p == 1 && offset >= 8 && offset < 31) ||
                                  (p == 4 && (offset == 0 || offset == 9));
                CHECK((context.values->weight == LITRYN_TYPOGRAPHY_BOLD) == bold);
            }
        }
    return true;
}

/* A document with an error is never rendered as written: what lowering finds stands in as its
 * bytes, marked (LANGUAGE "Problems and their stand-ins"), and what only evaluation finds refuses
 * the publication. Consumes the result. */
static bool not_as_written(litryn_result status, litryn_document_report *r)
{
    CHECK(status == LITRYN_OK);
    if (r->outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        const size_t stand_ins = litryn_document_stand_in_count(r->result);
        litryn_document_destroy(r->result);
        litryn_document_report_release(r);
        r->result = NULL;
        CHECK(stand_ins != 0);
        return true;
    }
    CHECK(!r->result);
    return true;
}

static bool whole_source(void)
{
    const char *expected[] = {"Opening paragraph.",
                              "This is Important: one sentence.",
                              "Note: First paragraph.",
                              "Second paragraph.",
                              "A versus B",
                              "Closing paragraph."};
    for (unsigned mode = 0; mode < 4; ++mode)
        for (unsigned bom = 0; bom < 2; ++bom)
            for (unsigned late = 0; late < 2; ++late)
                for (unsigned config = 0; config < 3; ++config)
                {
                    char source[4096];
                    char body[2048];
                    const char *configuration =
                        "\\style(basic,font-size:12pt,language:\"en-GB\")\n\\document(style:basic)";
                    if (config == 0)
                        CHECK(snprintf(body, sizeof(body), "%s\n\n%s", configuration,
                                       document_prose) > 0);
                    else if (config == 2)
                        CHECK(snprintf(body, sizeof(body), "%s\n\n%s", document_prose,
                                       configuration) > 0);
                    else
                        CHECK(snprintf(body, sizeof(body), "Opening paragraph.\n\n%s\n\n%s",
                                       configuration,
                                       document_prose + strlen("Opening paragraph.\n\n")) > 0);
                    CHECK(snprintf(source, sizeof(source), "%s\n\n%s", late ? body : document_setup,
                                   late ? document_setup : body) > 0);
                    if (bom)
                    {
                        memmove(source + 3, source, strlen(source) + 1);
                        memcpy(source, "\xef\xbb\xbf", 3);
                    }
                    fixture f;
                    CHECK(create(&f, source, mode == 3 ? 2 : mode));
                    CHECK(preamble_source(&f, source, mode));
                    litryn_document_report r;
                    CHECK(document_success(&f, &r) && document_text(r.result, expected, 6) &&
                          document_marks(litryn_document_realization(r.result)));
                    CHECK(litryn_document_call_count(r.result) == 5 && r.work.preparations == 1 &&
                          r.work.replays == 5 && r.work.callbacks == 5);
                    CHECK(preamble_mappings(litryn_document_realization(r.result), source));
                    litryn_luajit_view call;
                    /* Calls in evaluation order: a call, then its body, then the calls
                     * after it; each located by a substring unique in the source. */
                    const char *names[] = {"\\important{one", "\\important(prefix: \"Note",
                                           "\\versus{", "\\b{A}", "\\important(prefix: \"\")"};
                    for (size_t ci = 0; ci < 5; ++ci)
                    {
                        CHECK(litryn_document_call(r.result, ci, &call) == LITRYN_OK &&
                              call.invocation.whole.start >= (bom ? 3u : 0u) &&
                              source[call.invocation.whole.start] == '\\');
                        const char *at = strstr(source, names[ci]);
                        CHECK(at != NULL && call.invocation.whole.start == (size_t)(at - source));
                    }
                    destroy(&f);
                    litryn_document_identity identity;
                    CHECK(litryn_document_get_identity(r.result, &identity) == LITRYN_OK &&
                          identity.evaluation == 911 && identity.source_length == strlen(source));
                    litryn_luajit_view metadata;
                    CHECK(litryn_document_call(r.result, 0, &metadata) == LITRYN_OK &&
                          metadata.invocation.binding.result != NULL && metadata.content != NULL);
                    litryn_luajit_view sentinel = metadata;
                    CHECK(litryn_document_call(r.result, 5, &metadata) ==
                              LITRYN_ERROR_INVALID_ARGUMENT &&
                          memcmp(&sentinel, &metadata, sizeof(metadata)) == 0);
                    CHECK(document_text(r.result, expected, 6));
                    litryn_document_destroy(r.result);
                    litryn_document_report_release(&r);
                }
    puts("PASS whole source: six paragraphs, early/late setup and relocated defaults, five "
         "isolated calls, detached "
         "result");
    return true;
}

/* A check holds the Content of the opening run even after that source and result die.
 * The helper as well as both nested calls must stay out of the VM on each later read. */
static bool held_results(void)
{
    test_allocator_state memory = {0};
    litryn_publishing_lua_values *values = NULL;
    CHECK(litryn_publishing_lua_values_create(test_allocator_make(&memory), &values) == LITRYN_OK);
    litryn_publishing_lua_record(values);
    const char *starts[] = {"Before", "An unrelated note", "After"};
    for (size_t i = 0; i < 3; ++i)
    {
        char source[1024];
        const char *again = i ? "\n\n\\versus{\\b{A}}B" : "";
        CHECK(snprintf(source, sizeof(source), "%s\n\n%s\n\n\\versus{\\b{A}}B%s", document_setup,
                       starts[i], again) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_request q = document_request(&f);
        q.document.lua_values = values;
        if (i)
        {
            litryn_publishing_lua_freeze(values);
        }
        litryn_document_report r;
        const char *expected[] = {starts[i], "A versus B", "A versus B"};
        CHECK(document_requested(&q, &r) && document_text(r.result, expected, i ? 3 : 2));
        CHECK(litryn_document_call_count(r.result) == (i ? 4u : 2u));
        CHECK(r.work.preparations == (i ? 0u : 1u) && r.work.callbacks == (i ? 0u : 2u) &&
              r.work.replays == (i ? 0u : 2u));
        litryn_luajit_view call;
        CHECK(litryn_document_call(r.result, 1, &call) == LITRYN_OK);
        CHECK(call.invocation.whole.start == (size_t)(strstr(source, "\\b{A}") - source));
        CHECK(!i || (!call.work.vm_allocations && !call.work.setup_executions &&
                     !call.work.callback_executions && !r.work.instructions));
        if (i)
        {
            CHECK(litryn_document_call(r.result, 3, &call) == LITRYN_OK);
            CHECK(call.invocation.whole.start == (size_t)(strrchr(source, '\\') - source));
            CHECK(!call.work.vm_allocations && !call.work.setup_executions &&
                  !call.work.callback_executions);
        }
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    litryn_publishing_lua_values_destroy(values);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool source_preamble(void)
{
    const struct
    {
        const char *source, *expected;
    } cases[] = {
        {"", ""},
        {"Text.", "Text."},
        {"\\command(under, takes: inline){ return body }\n"
         "\\under{Text.}",
         "Text."},
        {"= Title\n- item\n1. item\n> quote\n`code` $ math $ **stars** ~~strike~~",
         "= Title - item 1. item > quote `code` $ math $ **stars** ~~strike~~"},
        {"`\\strong{text}` $ {body} $", "`text` $ body $"},
        {"`before\n-- [comment]\nafter`", "`before after`"},
        {"\\strong{`before--[[comment]]after`}", "`before--[[comment]]after`"},
        {"\\style(basic,font-size:12pt)\n\\document(style:basic)\nText.", "Text."},
        {"\\command(b, takes: inline){ return doc.strong({body=body}) }", ""},
        {"\\b{Text.}\n\\command(b, takes: inline){ return doc.strong({body=body}) }", "Text."},
        {"\n-- comment\n\\lua{}\nText.", "Text."},
        {"\\command(x, inputs: (s: string)){ return doc.text(s) }\n"
         "\\x(s:\"\xef\xbb\xbf\")",
         "\xef\xbb\xbf"},
        {"\\command(x){ return doc.text('\xef\xbb\xbf') }\n"
         "\\x",
         "\xef\xbb\xbf"},
        {"\\command(b, takes: inline){ return doc.strong({body=body}) }\n\\b{\xef"
         "\xbb"
         "\xbf"
         "Text.}",
         "\xef\xbb\xbf"
         "Text."},
        {" \xef\xbb\xbf"
         "Text.",
         "\xef\xbb\xbf"
         "Text."}};

    for (unsigned mode = 0; mode < 4; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
            for (unsigned bom = 0; bom < 2; ++bom)
            {
                char source[4096];
                CHECK(snprintf(source, sizeof(source), "%s%s", bom ? "\xef\xbb\xbf" : "",
                               cases[i].source) >= 0);
                fixture f;
                CHECK(create(&f, source, mode == 3 ? 2 : mode) &&
                      preamble_source(&f, source, mode));
                litryn_document_report r;
                CHECK(document_success(&f, &r));
                CHECK(realization_text(litryn_document_realization(r.result), cases[i].expected,
                                       NULL));
                CHECK(preamble_mappings(litryn_document_realization(r.result), source));
                CHECK(r.work.assembly.preamble_bytes == (strlen(source) < 3 ? strlen(source) : 3));
                destroy(&f);
                CHECK(realization_text(litryn_document_realization(r.result), cases[i].expected,
                                       NULL));
                litryn_document_destroy(r.result);
                litryn_document_report_release(&r);
            }
    /* These are Text holding bytes no UTF-8 holds, not incomplete preambles to discard: realized
     * as their bytes, each run standing as one U+FFFD where the text is set. */
    const char *invalid[] = {"\xef", "\xef\xbb", "\xef\xbbX", "\xef\xbb\xbeX"};
    const char *shown[] = {"\xef\xbf\xbd", "\xef\xbf\xbd", "\xef\xbf\xbdX"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < 3; ++i)
        {
            fixture f;
            CHECK(create(&f, invalid[i], mode));
            litryn_document_report r;
            CHECK(document_success(&f, &r) &&
                  realization_text(litryn_document_realization(r.result), shown[i], NULL));
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    fixture valid;
    CHECK(create(&valid, invalid[3], 2)); /* U+FEFE remains ordinary data. */
    litryn_document_report result;
    CHECK(document_success(&valid, &result) &&
          realization_text(litryn_document_realization(result.result), invalid[3], NULL));
    litryn_document_destroy(result.result);
    litryn_document_report_release(&result);
    destroy(&valid);
    puts("PASS document preamble: exact root BOM, empty/plain/configured/setup/late calls, "
         "interior generated/String/reference FEFF, partial bytes kept as text");
    return true;
}

static bool demand_and_isolation(void)
{
    const struct
    {
        const char *source, *first, *second;
        size_t calls;
    } cases[] = {
        {"\\command(omit, takes: inline){ return doc.content({}) }\n"
         "\\command(identity, takes: inline){ return body }\n"
         "\\command(important, takes: inline){ return "
         "doc.strong({body=doc.content({doc.text('Important: '),body})}) }\n"
         "\n"
         "Before \\omit{\\not-registered{Hidden}} after.\n"
         "\n"
         "\\identity{\\important{Visible.}}",
         "Before after.", "Important: Visible.", 3},
        {"\\command(stamp){ count=count+1;return doc.text(count==1 and 'first' or 'later') }\n"
         "\\lua{count=0;}\n"
         "\n"
         "\\stamp / \\stamp",
         "first / first", NULL, 2},
        {"\\command(identity, takes: inline){ return body }\n"
         "\\command(twice, takes: inline){ local "
         "child=doc.format({font_size=(2*em),body=body});return "
         "doc.content({doc.format({font_size=(10*pt),body=child}),doc.text(' / "
         "'),doc.format({font_size=(20*pt),body=child})}) }\n"
         "\n"
         "\\twice{\\identity{X}}",
         "X / X", NULL, 2},
        {"\\command(b, takes: inline){ return doc.strong({body=body}) "
         "}\n\nBefore\n\\b{important words}\nafter.",
         "Before important words after.", NULL, 1},
        {"Before \\b{A.\n\nB.} after.\n\n\\command(b, takes: blocks){ return "
         "doc.strong({body=body}) }",
         "Before A.", "B. after.", 1},
        {"\\command(b, takes: inline){ return doc.strong({body=body}) }\r\ra \\b{ b} c", "a b c",
         NULL, 1},
        {"\\command(important, takes: inline){ return doc.content({doc.text('Important: '),body}) "
         "}\n"
         "\n"
         "\\important{A}\n"
         "\n"
         "\\important{B}",
         "Important: A", "Important: B", 2},
        {"\\command(pair, inputs: (right: string, caption: string), takes: inline){ return "
         "doc.content({doc.text(right),doc.text(' / '),body,doc.text(' - '),doc.text(caption)}) "
         "}\n\n"
         "\\pair(caption:\"Caption\", right: \"B\"){A}",
         "B / A - Caption", NULL, 1},
        {"\\command(omit, takes: inline){ return doc.content({}) }\n"
         "\n"
         "Before \\omit{\\unknown(s:\"\\q\"){Hidden}} after.",
         "Before after.", NULL, 1},
        {"\\command(b, takes: inline){ return doc.strong({body=body}) "
         "}\r\n\r\nBefore\r\n\\b{words}\r\n-- "
         "note\r\n--\r\n--\r\nafter.",
         "Before words after.", NULL, 1},
        {"\\lua{return}", "", NULL, 0},
        {"Plain text.", "Plain text.", NULL, 0},
        {"\\command(omit, takes: inline){ return doc.content({}) }\n"
         "\n"
         "Before \\omit{\\lua{while true do end}} after.",
         "Before after.", NULL, 1}};

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            for (size_t repeat = 0; repeat < 2; ++repeat)
            {
                litryn_document_report r;
                CHECK(document_success(&f, &r));
                CHECK(realization_text(litryn_document_realization(r.result), cases[i].first,
                                       cases[i].second));
                CHECK(litryn_document_call_count(r.result) == cases[i].calls &&
                      r.work.replays == cases[i].calls);
                if (i == 2)
                {
                    CHECK(r.work.assembly.reused_calls == 1);
                    const litryn_content_realization *realized =
                        litryn_document_realization(r.result);
                    litryn_text_itemization_view view;
                    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized),
                                                      &view) == LITRYN_OK);
                    size_t found = 0;
                    size_t source_start = 0;
                    size_t occurrence = 0;
                    size_t basis = 0;
                    for (size_t m = 0; m < view.mapping_count; ++m)
                    {
                        const litryn_text_mapping map_value = litryn_text_mapping_get(&view, m);
                        const litryn_text_mapping *map = &map_value;
                        if (map->owner.domain != LITRYN_FLOW_AUTHORED || map->logical_length == 0)
                            continue;
                        CHECK(found < 2 && map->logical_length == 1 &&
                              *text_at(&view, map->logical_start) == 'X');
                        litryn_typography_context context;
                        CHECK(litryn_typography_get_context(view.typography, map->context,
                                                            &context) == LITRYN_OK);
                        CHECK(context.values->font_size.absolute.numerator == 5 &&
                              context.values->font_size.absolute.denominator ==
                                  (found == 0 ? 18u : 9u));
                        if (found == 0)
                        {
                            source_start = map->origin.start;
                            occurrence = map->owner.occurrence;
                            basis = test_context_basis(view.typography, &context,
                                                       LITRYN_TYPOGRAPHY_FONT_SIZE);
                        }
                        else
                            CHECK(map->origin.start == source_start &&
                                  map->owner.occurrence != occurrence &&
                                  test_context_basis(view.typography, &context,
                                                     LITRYN_TYPOGRAPHY_FONT_SIZE) != basis);
                        ++found;
                    }
                    CHECK(found == 2);
                }
                litryn_document_destroy(r.result);
                litryn_document_report_release(&r);
            }
            destroy(&f);
        }
    puts("PASS demand and isolation: omitted nested Lua, source-call reuse, fresh captures");
    return true;
}

/* Whether the last call a document's text shows is a problem standing in for itself, which the
 * editor's page marks read, each before it one that ran, and nothing of the text is marked. */
static bool stands_unmarked(const litryn_document_result *r)
{
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(r)), &v) == LITRYN_OK);
    const size_t calls = litryn_text_sequence_called(v.chunks, LITRYN_TEXT_CALLS);
    litryn_content_cursor at = {0};
    CHECK(calls != 0 && litryn_document_stand_in_count(r) == 1 &&
          litryn_document_problem_count(r) == 1 && litryn_document_call_count(r) == calls - 1);
    for (size_t k = 0; k < calls; ++k)
    {
        const litryn_content_call x = litryn_content_call_at(v.chunks, &at, k);
        CHECK(x.identity == k + 1 && x.problem == (k == calls - 1));
    }
    for (size_t i = 0; i < v.item_count; ++i)
    {
        litryn_typography_context context;
        CHECK(litryn_typography_get_context(v.typography, litryn_text_item_get(&v, i).context,
                                            &context) == LITRYN_OK &&
              !context.values->decoration && !context.values->color);
    }
    return true;
}

/* A problem in text stands in as its exact bytes, generated as literal text and unmarked: marks
 * are the editor's alone (LANGUAGE "Problems and their stand-ins"): an unknown command, an
 * incomplete inline body, a backslash that escapes nothing and braces that open no command's body.
 * The rest of the text is read as written, and evaluating again gives the same text. */
static bool problem_stand_ins(void)
{
    static const struct
    {
        const char *source;
        const char *text[2];
        size_t paragraphs;
    } cases[] = {
        {"A \\nobody{here} now.", {"A \\nobody{here} now."}, 1},
        {"\\section{X}", {"\\section{X}"}, 1},
        {"A \\strong{b c\n\nNext.", {"A \\strong{b c", "Next."}, 2},
        {"A \\ b.\n\nNext.", {"A \\ b.", "Next."}, 2},
        {"\\command(identity, takes: inline){ return body }\n\n\\identity{\\unknown{X}}",
         {"\\unknown{X}"},
         1},
        {"\\block{A {b} c.}\n\nNext.", {"A {b} c.", "Next."}, 2},
        {"\\block{\\strong{A}{B} c}", {"A{B} c"}, 1},
        {"\\heading{A {b} c}", {"A {b} c"}, 1},
        {"\\command(identity, takes: inline){ return body }\n\n\\identity{A {b} c}",
         {"A {b} c"},
         1},
        {"\\block{A {b \\strong{c}\n\nNext.", {"A {b \\strong{c}", "Next."}, 2},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        for (int again = 0; again < 2; ++again)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, 0));
            litryn_document_request q = document_request(&f);
            litryn_document_report r;
            CHECK(document_requested(&q, &r));
            CHECK(document_text(r.result, cases[i].text, cases[i].paragraphs));
            CHECK(stands_unmarked(r.result));
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    }
    puts("PASS document problem stand-ins: unknown command, incomplete body, stray backslash, bare "
         "braces");
    return true;
}

/* A problem's words stand apart as the text's do, a blank line in it ends a paragraph where one may
 * end, and spaces and tabs beside one another stay, one exact space each. It is the document's own
 * text: no limit of what a call may make holds it. */
static bool problem_white_space(void)
{
    static const char source[] = "A \\nobody{b\nc\r\nd\te  f\n\ng\n  h} i.\n\n"
                                 "\\heading{J \\nobody{k\n\nl} m}";
    static const char *const text[] = {"A \\nobody{b c d e  f", "g   h} i.", "J \\nobody{k l} m"};
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_document_request q = document_request(&f);
    q.operation.content.nodes = q.operation.content.edges = 1;
    q.operation.content.text_bytes = 4;
    litryn_document_report r;
    CHECK(document_requested(&q, &r));
    CHECK(document_text(r.result, text, 3) && litryn_document_stand_in_count(r.result) == 2);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(r.result)), &view) ==
          LITRYN_OK);
    size_t ordinary = 0;
    size_t exact = 0;
    for (size_t i = 0; i < view.item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_get(&view, i);
        ordinary += item.kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE;
        exact += item.kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE;
    }
    if (ordinary != 9 || exact != 4)
        fprintf(stderr, "%zu ordinary spaces and %zu exact ones\n", ordinary, exact);
    CHECK(ordinary == 9 && exact == 4);
    litryn_document_destroy(r.result);
    litryn_document_report_release(&r);
    destroy(&f);
    puts("PASS a problem's words and paragraphs part as the text's do, its runs of spaces stay");
    return true;
}

/* Whether the text's one problem is `code`, at `at` of the source, whose words say `said`: a call
 * in error, which stands in for itself. */
static bool call_in_error(const litryn_document_report *r, size_t at, unsigned code,
                          const char *said)
{
    if (r->outcome != LITRYN_DOCUMENT_EVALUATED)
        fprintf(stderr, "outcome %d limit %d: %.*s\n", (int)r->outcome, (int)r->limit,
                (int)r->runtime.diagnostic_length, r->diagnostic);
    CHECK(r->outcome == LITRYN_DOCUMENT_EVALUATED && r->result &&
          litryn_document_unknown_count(r->result) == 1);
    const litryn_semantic_issue issue = litryn_document_unknown(r->result, 0);
    const bool same = issue.kind == LITRYN_SEMANTIC_CALL_IN_ERROR &&
                      litryn_semantic_issue_code(&issue) == code && issue.origin.start == at &&
                      strstr(issue.label, said);
    if (!same)
        fprintf(stderr, "problem %u at %zu (%s), expected %u at %zu (%s)\n",
                (unsigned)litryn_semantic_issue_code(&issue), issue.origin.start, issue.label, code,
                at, said);
    return same && litryn_document_problem_count(r->result) == 1;
}

/* Helpers that fail, whatever for, are one problem where they are written, and every call stands as
 * its bytes without one of its own: the rest of the text is set. Of two \\luas the first holds the
 * helpers. */
static bool helpers_cost_their_calls(void)
{
    static const struct
    {
        const char *helpers;
        unsigned code; /* 0: the calls run. */
        size_t at;
        const char *said;
    } cases[] = {
        {"\\lua{x = nil + 1}\n", 3444, 0, "arithmetic"},
        {"\\lua{x = = 1}\n", 3444, 0, "near"},
        {"\\lua{return 1}\n", 3444, 0, ""},
        {"\\lua{while true do end}\n", 3444, 0, "does a loop never end?"},
        {"\\lua{said = 'Said'}\n\\lua{said = nil}\n", 0, 0, ""},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char source[256];
        (void)snprintf(source, sizeof(source),
                       "%s\\command(x){ return said }\n\\command(y, value: 2)\n"
                       "\\paginate(a){One \\x two \\x.}\n",
                       cases[i].helpers);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request q = document_unlimited(document_request(&f));
        q.document.publishing = graph.result;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_DOCUMENT_EVALUATED);
        const size_t told = litryn_document_unknown_count(r.result);
        CHECK(told == (cases[i].code != 0) &&
              litryn_document_problem_count(r.result) == (cases[i].code ? 2u : 0u) &&
              r.work.preparations == 1 && r.work.replays == (cases[i].code ? 0u : 2u));
        if (told)
        {
            const litryn_semantic_issue issue = litryn_document_unknown(r.result, 0);
            CHECK(litryn_semantic_issue_code(&issue) == cases[i].code &&
                  issue.origin.start == cases[i].at && strstr(issue.label, cases[i].said));
        }
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS helpers that fail cost only the calls, and are told once");
    return true;
}

/* A failed callback's diagnostic outlives its document. Reading it at a different location
 * runs neither the helper nor the callback. */
static bool held_failure(void)
{
    test_allocator_state memory = {0};
    litryn_publishing_lua_values *values = NULL;
    CHECK(litryn_publishing_lua_values_create(test_allocator_make(&memory), &values) == LITRYN_OK);
    litryn_publishing_lua_record(values);
    for (size_t i = 0; i < 2; ++i)
    {
        const char *source = i ? "\\command(oops){ return nothing() }\n\nA longer note. \\oops."
                               : "\\command(oops){ return nothing() }\n\nA note. \\oops.";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_request q = document_request(&f);
        q.document.lua_values = values;
        litryn_document_report r;
        CHECK(document_requested(&q, &r));
        CHECK(call_in_error(&r, (size_t)(strrchr(source, '\\') - source), 3199, "nothing"));
        CHECK(i ? !r.work.preparations && !r.work.replays && !r.work.callbacks &&
                      !r.work.instructions
                : r.work.callbacks == 1);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
        litryn_publishing_lua_freeze(values);
    }
    litryn_publishing_lua_values_destroy(values);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool refusals(void)
{
    const struct
    {
        const char *source;
        litryn_document_outcome outcome;
    } cases[] = {
        {"\\lua{while true do end}\n\n\\lua{while true do end}", LITRYN_DOCUMENT_ASSEMBLY},
        {"\\command(x, colour: red){ return nil }", LITRYN_DOCUMENT_MANIFEST},
        {"\\style(basic,font-size:0pt)\n\\document(style:basic)\n\n\\lua{while true do end}",
         LITRYN_DOCUMENT_CONTEXT},
        {"\\format(font-size:0pt){Text.}", LITRYN_DOCUMENT_REALIZATION},
        /* A native \\heading's level outside 1 to 6 refuses at realization. */
        {"\\heading(level: 7){X}", LITRYN_DOCUMENT_REALIZATION}};

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_document_request q = document_request(&f);
            litryn_document_report r;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            if (r.outcome != cases[i].outcome)
                fprintf(stderr, "refusal %zu got %d expected %d\n", i, r.outcome, cases[i].outcome);
            CHECK(r.outcome == cases[i].outcome && r.result == NULL && r.work.live_bytes == 0);
            if (i == 2)
                CHECK(r.work.preparations == 0 && r.work.callbacks == 0);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    {
        /* A call stopped at what the document has left of a limit refuses it, not the call: its
         * route is \\x inside \\identity's body. */
        fixture f;
        CHECK(create(&f,
                     "\\command(identity, takes: inline){ return body }\n"
                     "\\command(x){ while true do end }\n\n\\identity{\\x}",
                     0));
        litryn_document_request q = document_request(&f);
        q.limits.instructions = 500;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(!r.result && r.outcome == LITRYN_DOCUMENT_LIMIT &&
              r.limit == LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS && r.work.instructions <= 500);
        CHECK(r.route_count == 2 && !r.route_truncated && r.route[0].call == 1 &&
              r.route[0].parent_call == 0 && r.route[1].call == 0 &&
              r.route[1].parent_call == SIZE_MAX &&
              r.route[0].whole.start > r.route[1].whole.start);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    char source[4096];
    const char *prefix = "\\command(x, inputs: (s: string)){ while true do end }\n"
                         "\n"
                         "\\x(s:\"";
    size_t n = strlen(prefix);
    memcpy(source, prefix, n);
    for (size_t i = 0; i < 256; ++i)
    {
        memcpy(source + n, "\\u{41}", 6);
        n += 6;
    }
    memcpy(source + n, "\")", 3);
    fixture f;
    CHECK(create(&f, source, 2));
    litryn_document_request q = document_request(&f);
    q.binding.bytes = 64;
    litryn_document_report r;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          call_in_error(&r, strlen(prefix) - strlen("\\x(s:\""), 3038, "exceeds the binding") &&
          r.work.callbacks == 0);
    litryn_document_destroy(r.result);
    litryn_document_report_release(&r);
    destroy(&f);
    puts("PASS document refusals: root validation/discovery before execution, a call stopped at "
         "the document's limit, escaped String BIND guard");
    return true;
}

static bool failures(void)
{
    const char *sources[] = {"\\command(x, inputs: (s: \"prefix \"), takes: inline){ return "
                             "doc.content({doc.text(s),body}) }\n"
                             "\n"
                             "\\x(s:\"A\\u{41}\"){One.}\n"
                             "\n"
                             "\\x{Two.}",
                             "\\command(x, takes: inline){ return body }\n"
                             "\\command(bad){ return 1 }\n"
                             "\n"
                             "\\x{One.}\n"
                             "\n"
                             "\\x{\\bad}"};
    fixture retained_source;
    CHECK(create(&retained_source, sources[0], 0));
    litryn_document_report retained;
    CHECK(document_success(&retained_source, &retained));
    destroy(&retained_source);
    for (size_t example = 0; example < 2; ++example)
    {
        fixture f;
        CHECK(create(&f, sources[example], 2));
        litryn_document_request q = document_request(&f);
        test_allocator_state state = {0};
        litryn_document_report r;
        CHECK(litryn_document_evaluate(test_allocator_make(&state), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_DOCUMENT_EVALUATED);
        CHECK(!example ||
              call_in_error(&r, (size_t)(strstr(sources[1], "{\\bad}") - sources[1]) + 1, 3037,
                            "returned something other than text or content"));
        const size_t attempts = state.attempts;
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        CHECK(state.live_count == 0 && !state.metadata_error);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            state = (test_allocator_state){.fail_on_attempt = fail};
            litryn_document_report sentinel = {.outcome = LITRYN_DOCUMENT_REALIZATION,
                                               .result = (void *)(uintptr_t)1};
            litryn_document_report out = sentinel;
            const litryn_result status =
                litryn_document_evaluate(test_allocator_make(&state), &q, &out);
            if (status != LITRYN_ERROR_OUT_OF_MEMORY)
                fprintf(stderr, "allocation %zu/%zu example %zu status %d outcome %d\n", fail,
                        attempts, example, status, out.outcome);
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY &&
                  memcmp(&out, &sentinel, sizeof(out)) == 0 && state.live_count == 0 &&
                  !state.metadata_error);
            CHECK(realization_text(litryn_document_realization(retained.result), "AAOne.",
                                   "prefix Two."));
            state.fail_on_attempt = 0;
            CHECK(litryn_document_evaluate(test_allocator_make(&state), &q, &out) == LITRYN_OK);
            CHECK(out.outcome == LITRYN_DOCUMENT_EVALUATED &&
                  realization_text(litryn_document_realization(out.result),
                                   example ? "One." : "AAOne.", example ? "\\bad" : "prefix Two."));
            litryn_document_destroy(out.result);
            litryn_document_report_release(&out);
            CHECK(state.live_count == 0 && !state.metadata_error);
        }
        printf("PASS document allocation/retry: example=%zu sites=%zu\n", example, attempts);
        destroy(&f);
    }
    CHECK(realization_text(litryn_document_realization(retained.result), "AAOne.", "prefix Two."));
    litryn_document_destroy(retained.result);
    litryn_document_report_release(&retained);
    return true;
}

static bool presentation_provenance(void)
{
    char source[4096];
    CHECK(
        snprintf(
            source, sizeof(source),
            "\\style(basic,font-size:12pt,language:\"en-GB\")\n\\document(style:basic)\n\n%s\n\n%s",
            document_setup, document_prose) > 0);
    fixture f;
    CHECK(create(&f, source, 2));
    litryn_document_report report;
    CHECK(document_success(&f, &report));
    const litryn_content_realization *realized = litryn_document_realization(report.result);
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &v) == LITRYN_OK);
    size_t generated = 0;
    size_t authored = 0;
    size_t trivia = 0;
    CHECK(document_marks(realized));
    for (size_t i = 0; i < v.mapping_count; ++i)
    {
        const litryn_text_mapping m_value = litryn_text_mapping_get(&v, i);
        const litryn_text_mapping *m = &m_value;
        litryn_content_occurrence o;
        litryn_content_cursor at = {0};
        CHECK(litryn_content_realization_occurrence(realized, &at, m->owner.occurrence, &o) ==
              LITRYN_OK);
        if (m->owner.domain == LITRYN_FLOW_GENERATED)
        {
            ++generated;
            litryn_luajit_view call;
            CHECK(o.call < 5 && litryn_document_call(report.result, o.call, &call) == LITRYN_OK);
            const litryn_content_call made = litryn_content_call_at(v.chunks, &at, o.call);
            CHECK(made.identity == o.call + 1 && !made.problem &&
                  litryn_authored_handle_equal(made.invocation, call.invocation.invocation));
        }
        else if (m->owner.domain == LITRYN_FLOW_AUTHORED)
        {
            ++authored;
            CHECK(litryn_authored_handle_is_valid(m->text) &&
                  m->origin.start + m->origin.length <= strlen(source));
        }
        else
        {
            ++trivia;
            CHECK(m->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA &&
                  !litryn_authored_handle_is_valid(m->text));
        }
    }
    CHECK(generated > 0 && authored > 0 && trivia > 0);
    destroy(&f);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);

    CHECK(create(
        &f,
        "\\style(basic,font-size:1.2em)\n\\document(style:basic)\n"
        "\n"
        "\\command(x, takes: inline){ return "
        "doc.format({font_size=(0.5*em),font_weight=400,body=body}) }\n"
        "\n"
        "A \\format(font-size:1.5em,font-weight:700){B \\x{C \\format(font-size:2em){D}} E} F",
        1));
    CHECK(document_success(&f, &report));
    realized = litryn_document_realization(report.result);
    CHECK(realization_text(realized, "A B C D E F", NULL));
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &v) == LITRYN_OK);
    const unsigned numerator[] = {1, 1, 1, 1, 1, 1};
    const unsigned denominator[] = {6, 4, 8, 4, 4, 6};
    size_t found = 0;
    for (size_t i = 0; i < v.item_count; ++i)
    {
        const litryn_text_item item_value = litryn_text_item_get(&v, i);
        const litryn_text_item *item = &item_value;
        if (item->kind != LITRYN_TEXT_ITEM_TEXT)
            continue;
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(v.typography, item->context, &c) == LITRYN_OK);
        for (size_t j = 0; j < item->logical_length; ++j)
        {
            const unsigned char ch = *text_at(&v, item->logical_start + j);
            CHECK(ch >= 'A' && ch <= 'F');
            const size_t n = ch - 'A';
            CHECK(c.values->font_size.absolute.numerator == numerator[n] &&
                  c.values->font_size.absolute.denominator == denominator[n] &&
                  c.values->font_size.em.numerator == 0);
            CHECK((c.values->weight == LITRYN_TYPOGRAPHY_BOLD) == (ch == 'B' || ch == 'E'));
            ++found;
        }
    }
    CHECK(found == 6);
    destroy(&f);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);

    /* Lua's `italic = 'toggle'` flips what the text would have without it, as source's: upright
     * inside italic, italic over upright, and back again nested. */
    CHECK(create(&f,
                 "\\command(t, takes: inline){ return doc.format({italic='toggle',body=body}) }\n"
                 "\n"
                 "A \\t{B} \\format(italic:true){C \\t{D \\t{E}}} F",
                 1));
    CHECK(document_success(&f, &report));
    realized = litryn_document_realization(report.result);
    CHECK(realization_text(realized, "A B C D E F", NULL));
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &v) == LITRYN_OK);
    found = 0;
    for (size_t i = 0; i < v.item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_get(&v, i);
        if (item.kind != LITRYN_TEXT_ITEM_TEXT)
            continue;
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(v.typography, item.context, &c) == LITRYN_OK);
        for (size_t j = 0; j < item.logical_length; ++j)
        {
            const unsigned char ch = *text_at(&v, item.logical_start + j);
            CHECK(ch >= 'A' && ch <= 'F');
            CHECK((c.values->style == LITRYN_TYPOGRAPHY_ITALIC) ==
                  (ch == 'B' || ch == 'C' || ch == 'E'));
            ++found;
        }
    }
    CHECK(found == 6);
    destroy(&f);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    /* Lua's `features` is source's list: canonical, replacing what the text inherits. */
    CHECK(create(&f,
                 "\\command(t, takes: inline){ return doc.format({features={'zero','-calt'},"
                 "body=body}) }\n"
                 "\n"
                 "A \\t{B} \\format(features: [\"case\"]){C \\t{D}}",
                 1));
    CHECK(document_success(&f, &report));
    realized = litryn_document_realization(report.result);
    CHECK(realization_text(realized, "A B C D", NULL));
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &v) == LITRYN_OK);
    found = 0;
    for (size_t i = 0; i < v.item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_get(&v, i);
        if (item.kind != LITRYN_TEXT_ITEM_TEXT)
            continue;
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(v.typography, item.context, &c) == LITRYN_OK);
        const char *list = "";
        if (c.values->features.length)
            CHECK(litryn_typography_get_text(v.typography, c.values->features, &list) == LITRYN_OK);
        for (size_t j = 0; j < item.logical_length; ++j)
        {
            const unsigned char ch = *text_at(&v, item.logical_start + j);
            const char *expected = ch == 'B' || ch == 'D' ? "-calt+zero" : ch == 'C' ? "+case" : "";
            if (ch == ' ')
                continue;
            CHECK(c.values->features.length == strlen(expected) &&
                  !memcmp(list, expected, strlen(expected)));
            ++found;
        }
    }
    CHECK(found == 4);
    destroy(&f);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    /* Lua's `kerning = 'optical'` is source's: the outlines' spacing, the face's kerning off. */
    CHECK(create(&f,
                 "\\command(k, takes: inline){ return doc.format({kerning='optical',body=body}) }\n"
                 "\n"
                 "A \\k{B}",
                 1));
    CHECK(document_success(&f, &report));
    realized = litryn_document_realization(report.result);
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &v) == LITRYN_OK);
    found = 0;
    for (size_t i = 0; i < v.item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_get(&v, i);
        if (item.kind != LITRYN_TEXT_ITEM_TEXT)
            continue;
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(v.typography, item.context, &c) == LITRYN_OK);
        for (size_t j = 0; j < item.logical_length; ++j)
        {
            const unsigned char ch = *text_at(&v, item.logical_start + j);
            if (ch != 'A' && ch != 'B')
                continue;
            const litryn_u64 optical = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_OPTICAL,
                             kern = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_KERN;
            CHECK(ch == 'B'
                      ? (c.values->features_on & optical) && (c.values->features_off & kern)
                      : !(c.values->features_on & optical) && !(c.values->features_off & kern));
            ++found;
        }
    }
    CHECK(found == 2);
    destroy(&f);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    puts("PASS document presentation/provenance: exact default/generated/source em chain, false "
         "reset, per-call mappings, Lua's italic toggle, features and optical kerning as source's");
    return true;
}

static bool limits(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(x, inputs: (s: string), takes: inline){ return "
                 "doc.content({doc.text(s),body}) }\n"
                 "\n"
                 "\\x(s:\"prefix\"){A}\n"
                 "\n"
                 "\\x(s:\"prefix\"){B}\n"
                 "\n"
                 "\\x(s:\"prefix\"){C}",
                 2));
    litryn_document_request base = document_request(&f);
    litryn_document_report full;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &base, &full) == LITRYN_OK &&
          full.outcome == LITRYN_DOCUMENT_EVALUATED);
    for (size_t axis = 0; axis < 17; ++axis)
        for (int delta = -1; delta <= 1; ++delta)
        {
            litryn_document_request q = base;
            const litryn_document_work *w = &full.work;
            const size_t offset = (size_t)(delta + 1);
            if (axis == 0)
                q.limits.calls = 3 - 1 + offset;
            if (axis == 1)
                /* The inherited hook policy stops AT its poll count. */
                q.limits.instructions = w->instructions + offset;
            if (axis == 2)
                q.limits.native_operations = w->native_operations - 1 + offset;
            if (axis == 3)
                q.limits.payload_bytes = w->payload_bytes - 1 + offset;
            if (axis == 4)
                q.limits.graph_nodes = w->graph_nodes - 1 + offset;
            if (axis == 5)
                q.limits.storage_bytes = w->peak_bytes - 1 + offset;
            if (axis == 6)
                q.limits.binding_bytes = w->binding_bytes - 1 + offset;
            if (axis == 7)
                q.limits.table_entries = w->table_entries - 1 + offset;
            if (axis == 8)
                q.limits.graph_edges = w->graph_edges - 1 + offset;
            if (axis == 9)
                q.limits.graph_bytes = w->graph_bytes - 1 + offset;
            if (axis == 10)
                q.limits.binding_visits = w->binding_visits - 1 + offset;
            if (axis == 11)
                q.limits.flow.visits = w->context.flow.visits + w->assembly.flow.visits +
                                       w->realization.flow.visits - 1 + offset;
            if (axis == 12)
                q.limits.flow.inspected_bytes = w->context.flow.bytes + w->assembly.flow.bytes +
                                                w->realization.flow.bytes - 1 + offset;
            if (axis == 13)
                q.limits.flow.records = w->context.flow.records + w->assembly.flow.records +
                                        w->realization.flow.records - 1 + offset;
            if (axis == 14)
                q.limits.flow.logical_bytes = w->realization.flow.logical - 1 + offset;
            if (axis == 15)
                q.limits.flow.depth =
                    (w->assembly.depth > w->realization.depth ? w->assembly.depth
                                                              : w->realization.depth) -
                    1 + offset;
            if (axis == 16)
            {
                size_t peak = w->context.peak_bytes;
                if (w->assembly.peak_bytes > peak)
                    peak = w->assembly.peak_bytes;
                if (w->realization.peak_bytes > peak)
                    peak = w->realization.peak_bytes;
                q.limits.flow.storage_bytes = peak - 1 + offset;
            }
            litryn_document_report r;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            if ((delta >= 0) != (r.outcome == LITRYN_DOCUMENT_EVALUATED))
                fprintf(stderr, "limit axis=%zu delta=%d outcome=%d runtime=%d limit=%d\n", axis,
                        delta, r.outcome, r.runtime.outcome, r.limit);
            CHECK((delta >= 0) == (r.outcome == LITRYN_DOCUMENT_EVALUATED));
            if (delta < 0)
            {
                CHECK(r.result == NULL && r.work.live_bytes == 0);
                if (axis == 0)
                    CHECK(r.assembly.limit == LITRYN_FLOW_LIMIT_RECORDS);
                if (axis && axis < 11)
                {
                    static const litryn_document_limit ran_out[] = {
                        LITRYN_DOCUMENT_LIMIT_NONE,    LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS,
                        LITRYN_DOCUMENT_LIMIT_NATIVE,  LITRYN_DOCUMENT_LIMIT_PAYLOAD,
                        LITRYN_DOCUMENT_LIMIT_GRAPH,   LITRYN_DOCUMENT_LIMIT_STORAGE,
                        LITRYN_DOCUMENT_LIMIT_BINDING, LITRYN_DOCUMENT_LIMIT_TABLE,
                        LITRYN_DOCUMENT_LIMIT_GRAPH,   LITRYN_DOCUMENT_LIMIT_GRAPH,
                        LITRYN_DOCUMENT_LIMIT_BINDING,
                    };
                    CHECK(r.outcome == LITRYN_DOCUMENT_LIMIT && r.limit == ran_out[axis]);
                }
                if (axis >= 11)
                {
                    const litryn_flow_limit causes[] = {
                        LITRYN_FLOW_LIMIT_VISITS,  LITRYN_FLOW_LIMIT_BYTES,
                        LITRYN_FLOW_LIMIT_RECORDS, LITRYN_FLOW_LIMIT_LOGICAL,
                        LITRYN_FLOW_LIMIT_DEPTH,   LITRYN_FLOW_LIMIT_STORAGE};
                    CHECK((axis == 15 ? r.assembly.limit : r.realization.limit) ==
                          causes[axis - 11]);
                }
                printf("document limit axis=%zu document=%d runtime=%d content=%d "
                       "command=%d binding=%d assembly=%d realization=%d\n",
                       axis, r.limit, r.runtime.outcome, r.runtime.content_outcome,
                       r.runtime.invocation.outcome,
                       r.runtime.invocation.binding.work.flow.exceeded, r.assembly.limit,
                       r.realization.limit);
            }
            else
                CHECK(litryn_document_call_count(r.result) == 3);
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
        }
    const char *expected[] = {"prefixA", "prefixB", "prefixC"};
    CHECK(document_text(full.result, expected, 3));
    litryn_document_destroy(full.result);
    litryn_document_report_release(&full);
    destroy(&f);
    const char *cases[] = {
        "\\lua{while true do end}",
        "\\command(x){ local function spin() while true do end end;spin() }\n"
        "\n"
        "\\x",
        "\\command(x){ local p=doc.content({}); for i=1,35 do p=doc.content({p,p}) end return p }\n"
        "\n"
        "\\x"};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(create(&f, cases[i], 1));
        litryn_document_request q = document_request(&f);
        q.limits.instructions = 2000;
        q.limits.flow.visits = 1000;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.result == NULL);
        if (i < 2)
            CHECK(r.limit == LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS && r.work.instructions <= 2000);
        else
            CHECK(r.outcome == LITRYN_DOCUMENT_ASSEMBLY &&
                  r.assembly.outcome == LITRYN_ASSEMBLY_LIMIT &&
                  r.assembly.limit == LITRYN_FLOW_LIMIT_VISITS);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    puts("PASS document cumulative limits: calls, instructions, native work, loads, graph nodes, "
         "retained peak storage, table/binding, graph edges/bytes, all flow caps; empty "
         "DAG visits");
    return true;
}

static bool source_updates(void)
{
    const char *texts[] = {
        "\\command(x, inputs: (s: \"P\"), takes: inline){ return "
        "doc.content({doc.text(s),body}) }\n"
        "\n"
        "\\x{A}",
        "\\command(x, inputs: (s: \"Q\"), takes: inline){ return "
        "doc.content({doc.text(s),body}) }\n"
        "\n"
        "\\x{B}",
        "\\style(basic,font-size:12pt)\n\\document(style:basic)\n"
        "\n"
        "\\x(s:\"R\"){C}\n"
        "\n"
        "\\command(x, inputs: (s: \"Q\"), takes: inline){ return "
        "doc.content({doc.text(s),body}) }\n",
        "\\style(basic,font-size:12pt)\n\\document(style:basic)\n"
        "\n"
        "\\x(s:12){C}\n"
        "\n"
        "\\command(x, inputs: (s: \"Q\"), takes: inline){ return "
        "doc.content({doc.text(s),body}) }\n",
        "\\style(basic,font-size:12pt)\n\\document(style:basic)\n"
        "\n"
        "\\x(s:\"S\"){D}\n"
        "\n"
        "\\command(x, inputs: (s: \"Q\"), takes: inline){ return "
        "doc.content({doc.text(s),body}) }\n",
        "\\b{X}\n\n\\command(b, takes: inline){ return doc.strong({body=body}) }",
        "\\b{X}\n\n\\command(b, takes: inline){ doc.emph({body=body}) }",
        "Plain.",
        "\\command(b, takes: inline){ return doc.strong({body=body}) }\n\n\\b{Again.}"};
    const char *expected[] = {"PA", "QB", "RC", "\\x(s:12){C}", "SD", "X", "X", "Plain.", "Again."};
    fixture f;
    CHECK(create(&f, texts[0], 2));
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_authored_result *initial = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_authored_update_initialize(allocator, f.source, f.syntax, source_id, &initial,
                                            &sidecar, NULL) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    f.authored = initial;
    litryn_document_report prior;
    CHECK(document_success(&f, &prior));
    for (size_t i = 1; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        const litryn_document_request stale = document_request(&f);
        const size_t old_length = strlen(texts[i - 1]);
        const size_t new_length = strlen(texts[i]);
        size_t prefix = 0;
        size_t suffix = 0;
        while (prefix < old_length && prefix < new_length &&
               texts[i - 1][prefix] == texts[i][prefix])
            ++prefix;
        while (suffix < old_length - prefix && suffix < new_length - prefix &&
               texts[i - 1][old_length - suffix - 1] == texts[i][new_length - suffix - 1])
            ++suffix;
        const litryn_u64 revision = litryn_source_revision(f.source);
        const litryn_source_edit edit = {prefix, old_length - prefix - suffix, texts[i] + prefix,
                                         new_length - prefix - suffix};
        const litryn_text_change change = {prefix, edit.delete_length, edit.insert_length};
        const litryn_text_transition transition = {revision,   revision + 1, old_length,
                                                   new_length, &change,      1};
        CHECK(litryn_source_apply(f.source, revision, &edit, 1) == LITRYN_OK);
        litryn_document_report sentinel = {.result = (void *)(uintptr_t)1};
        litryn_document_report untouched = sentinel;
        CHECK(litryn_document_evaluate(allocator, &stale, &untouched) ==
                  LITRYN_ERROR_REVISION_MISMATCH &&
              memcmp(&sentinel, &untouched, sizeof(sentinel)) == 0);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_result *next = NULL;
        litryn_authored_sidecar *next_sidecar = NULL;
        CHECK(litryn_authored_update(f.authored, sidecar, f.source, f.syntax, source_id,
                                     &transition, evidence, &next, &next_sidecar,
                                     NULL) == LITRYN_OK);
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_sidecar_destroy(sidecar);
        litryn_authored_result_destroy(f.authored);
        f.authored = next;
        sidecar = next_sidecar;
        CHECK(litryn_source_compact(f.source, revision + 1) == LITRYN_OK);
        fixture fresh;
        CHECK(create(&fresh, texts[i], 0));
        for (size_t route = 0; route < 2; ++route)
        {
            const fixture *selected = route ? &fresh : &f;
            const litryn_document_request q = document_request(selected);
            litryn_document_report r;
            CHECK(litryn_document_evaluate(allocator, &q, &r) == LITRYN_OK);
            CHECK(r.outcome == LITRYN_DOCUMENT_EVALUATED &&
                  realization_text(litryn_document_realization(r.result), expected[i], NULL));
            CHECK(litryn_document_unknown_count(r.result) == (i == 3));
            litryn_document_identity identity;
            CHECK(litryn_document_get_identity(r.result, &identity) == LITRYN_OK &&
                  identity.revision == litryn_source_revision(selected->source) &&
                  identity.source_length == strlen(texts[i]));
            for (size_t j = 0; j < litryn_document_call_count(r.result); ++j)
            {
                litryn_luajit_view call;
                CHECK(litryn_document_call(r.result, j, &call) == LITRYN_OK &&
                      call.revision == identity.revision &&
                      call.source_length == identity.source_length);
            }
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
        }
        destroy(&fresh);
        CHECK(realization_text(litryn_document_realization(prior.result), "PA", NULL));
    }
    litryn_authored_sidecar_destroy(sidecar);
    destroy(&f);
    CHECK(realization_text(litryn_document_realization(prior.result), "PA", NULL));
    litryn_document_destroy(prior.result);
    litryn_document_report_release(&prior);
    puts("PASS document source updates: actual lexer/CST/authored publication, compaction, fresh "
         "oracle, stale requests and retained prior result");
    return true;
}

static bool work_axes(void)
{
    const size_t counts[] = {0, 100, 1000};
    litryn_document_work previous = {0};
    for (size_t axis = 0; axis < 3; ++axis)
        for (size_t n = 0; n < 3; ++n)
        {
            char source[24000];
            size_t used = (size_t)snprintf(source, sizeof(source),
                                           "\\command(x, takes: inline){ return body }\n"
                                           "\n");
            if (axis == 0)
                for (size_t i = 0; i < counts[n]; ++i)
                {
                    memcpy(source + used, "word.\n\n", 7);
                    used += 7;
                }
            memcpy(source + used, "\\x{", 3);
            used += 3;
            if (axis == 1)
                for (size_t i = 0; i < counts[n]; ++i)
                {
                    memcpy(source + used, "word ", 5);
                    used += 5;
                }
            memcpy(source + used, "X}", 2);
            used += 2;
            if (axis == 2)
                for (size_t i = 0; i < counts[n] / 10; ++i)
                {
                    memcpy(source + used, " \\x{X}", 6);
                    used += 6;
                }
            source[used] = 0;
            fixture f;
            CHECK(create(&f, source, 1));
            litryn_document_report r;
            CHECK(document_success(&f, &r));
            if (n && axis < 2)
            {
                CHECK(r.work.preparations == previous.preparations &&
                      r.work.replays == previous.replays &&
                      r.work.instructions == previous.instructions &&
                      r.work.binding_visits == previous.binding_visits &&
                      r.work.binding_bytes == previous.binding_bytes);
                CHECK(r.work.assembly.flow.bytes + r.work.realization.flow.bytes >
                      previous.assembly.flow.bytes + previous.realization.flow.bytes);
            }
            if (n && axis == 2)
                CHECK(r.work.replays > previous.replays &&
                      r.work.payload_bytes > previous.payload_bytes);
            printf("document work axis=%zu n=%zu prepare=%zu replay=%zu callbacks=%zu payload=%zu "
                   "polls=%llu binding=%zu/%zu assembly=%zu/%zu realization=%zu/%zu peak=%zu\n",
                   axis, counts[n], r.work.preparations, r.work.replays, r.work.callbacks,
                   r.work.payload_bytes, (unsigned long long)r.work.instructions,
                   r.work.binding_visits, r.work.binding_bytes, r.work.assembly.flow.visits,
                   r.work.assembly.flow.bytes, r.work.realization.flow.visits,
                   r.work.realization.flow.bytes, r.work.peak_bytes);
            previous = r.work;
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    puts("PASS document work axes: source and reached bodies scale independently of fixed "
         "binding/replay, distinct calls charge repeated setup");
    return true;
}

static bool construction_axes(void)
{
    for (size_t axis = 0; axis < 5; ++axis)
        for (size_t step = 0; step < 3; ++step)
        {
            char source[24000];
            size_t used = 0;
            const size_t n = step == 0 ? 0 : step == 1 ? 20 : 100;
            if (axis == 0)
            {
                for (size_t i = 0; i < n; ++i)
                    used += (size_t)snprintf(source + used, sizeof(source) - used,
                                             "\\command(unused%zu, inputs: (s: \"value\")){ return "
                                             "doc.content({}) }\n",
                                             i);
                used += (size_t)snprintf(source + used, sizeof(source) - used,
                                         "\\command(x){ return doc.text('X') }\n\n\\x");
            }
            else if (axis == 1 || axis == 2)
            {
                const size_t count = axis == 1 ? step * 4 : n;
                used = (size_t)snprintf(
                    source, sizeof(source),
                    "\\command(x, takes: inline){ local p=body;for i=1,%zu do p=%s end;return p }\n"
                    "\n"
                    "\\x{X}",
                    count, axis == 1 ? "doc.content({p,p})" : "doc.strong({body=p})");
            }
            else
            {
                used = (size_t)snprintf(source, sizeof(source),
                                        "\\command(x, inputs: (s: string)){ return doc.text(s) }\n"
                                        "\n"
                                        "\\x(s:\"");
                for (size_t i = 0; i < n; ++i)
                {
                    const char *piece = axis == 3 ? "A" : "\\u{41}";
                    const size_t len = strlen(piece);
                    memcpy(source + used, piece, len);
                    used += len;
                }
                memcpy(source + used, "\")", 3);
                used += 2;
            }
            CHECK(used < sizeof(source));
            fixture f;
            CHECK(create(&f, source, 1));
            const litryn_document_request q = document_request(&f);
            litryn_document_report r;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
                  r.outcome == LITRYN_DOCUMENT_EVALUATED);
            CHECK(r.work.preparations == 1 && r.work.replays == 1 && r.work.callbacks == 1);
            litryn_text_itemization_view v;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(r.result)),
                      &v) == LITRYN_OK);
            const size_t expected = axis == 1 ? (size_t)1 << (step * 4) : axis >= 3 ? n : 1;
            CHECK(v.utf8_length == expected);
            for (size_t i = 0; i < expected; ++i)
                CHECK(*text_at(&v, i) == (axis >= 3 ? 'A' : 'X'));
            if (axis == 0)
                CHECK(r.work.binding_bytes == 1);
            if (axis == 1)
                CHECK(r.work.assembly.references == expected);
            if (axis >= 3)
            {
                litryn_luajit_view call;
                CHECK(litryn_document_call(r.result, 0, &call) == LITRYN_OK);
                CHECK(call.invocation.binding.work.decoded_bytes == n &&
                      call.invocation.binding.work.flow.bytes == 2 + n * (axis == 3 ? 1 : 6));
            }
            printf("document construction axis=%zu n=%zu payload=%zu bind=%zu/%zu "
                   "graph=%zu/%zu/%zu visits=%zu depth=%zu logical=%zu peak=%zu\n",
                   axis, n, r.work.payload_bytes, r.work.binding_visits, r.work.binding_bytes,
                   r.work.graph_nodes, r.work.graph_edges, r.work.graph_bytes,
                   r.work.assembly.flow.visits, r.work.assembly.depth, v.utf8_length,
                   r.work.peak_bytes);
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    puts("PASS document independent declarations, repeated occurrence, depth, literal/escaped "
         "binding "
         "and generated-byte axes");
    return true;
}

/* Literal groups are exact data at command inputs and values; outside a
 * preserving command their whitespace displays like ordinary prose. */
static bool literal_groups(void)
{
    const struct
    {
        const char *source;
        const char *text;
    } cases[] = {
        {"\\format(font-size: 14pt)[[a {b} \\c -- d]]", "a {b} \\c -- d"},
        {"Before \\strong[[x   y]] after", "Before x y after"},
        {"\\heading(level: 1)[[\n  C -- tips  \n]]", "C -- tips"},
        {"\\format(font-size: 14pt)[=[\n-- a\n\n]] b\n]=]", "-- a ]] b"},
        {"\\command(echo, takes: inline){ return body }\n"
         "\n"
         "\\echo[[\\x {y}]]",
         "\\x {y}"},
        {"\\command(say, inputs: (s: string)){ return doc.text(s) }\n"
         "\n"
         "\\say(s: [[a \"b\" \\n]])",
         "a \"b\" \\n"},
    };

    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_document_report r;
            const char *expected[] = {cases[i].text};
            if (!document_success(&f, &r) || !document_text(r.result, expected, 1))
            {
                fprintf(stderr, "literal group case %zu mode %u: outcome %d\n", i, mode, r.outcome);
                return false;
            }
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
        /* An unterminated group owns through EOF and is a syntax error. */
        fixture f;
        CHECK(create(&f, "\\format(font-size: 14pt)[[open\n\nrest", mode));
        litryn_document_report r;
        const litryn_document_request request = document_request(&f);
        CHECK(
            not_as_written(litryn_document_evaluate(litryn_allocator_system(), &request, &r), &r));
        destroy(&f);
    }
    return true;
}

/* \verb{...} and \verb[[...]] preserve literal spaces/tabs; \verbatim also preserves line endings
 * and blank lines inside one never-justified, never-hyphenated paragraph. */
static bool literal_commands(void)
{
    const struct
    {
        const char *source;
        size_t count;
        const char *text[3];
    } cases[] = {
        {"Run \\verb[[ls  -l\t--all]] now.", 1, {"Run ls  -l --all now."}},
        {"\\verb[=[a ]] {b} \\c]=] and \\verb[[]] end", 1, {"a ]] {b} \\c and end"}},
        {"\\verb[[a\n  b]]", 1, {"a   b"}},
        {"\\verbatim[[\ndef f():\n    return 1\n\nend\n]]", 1, {"def f():\n    return 1\n\nend"}},
        {"Before\n\\verbatim[[\r\nx\r\n  y\r\n]]\nAfter", 3, {"Before", "x\n  y", "After"}},
        {"\\verbatim[[\n-- data \\strong{x}\n]]", 1, {"-- data \\strong{x}"}},
        {"Run \\verb{tool --help} now.", 1, {"Run tool --help now."}},
        {"\\verb{a {b} \\c}", 1, {"a {b} \\c"}},
        {"\\verbatim{\nif x {\n    y()\n}\n}", 1, {"if x {\n    y()\n}"}},
        /* One body: a second literal group is prose after the command (LANGUAGE §12). */
        {"\\verb[[a]][[b]]", 1, {"a[[b]]"}},
    };

    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_document_report r;
            if (!document_success(&f, &r) ||
                !document_text(r.result, cases[i].text, cases[i].count))
            {
                fprintf(stderr, "literal command case %zu mode %u\n", i, mode);
                return false;
            }
            litryn_text_itemization_view items;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(r.result)),
                      &items) == LITRYN_OK);
            for (size_t p = 0; p < items.paragraph_count; ++p)
            {
                const litryn_composition_spec *spec =
                    &litryn_text_paragraph_of(&items, p)->paragraph_composition;
                const bool listing = strstr(cases[i].source, "\\verbatim") != NULL &&
                                     (cases[i].count == 1 || p == 1);
                CHECK(!listing || !spec->present || (!spec->justify && !spec->hyphenation));
            }
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
        const char *invalid[] = {"\\verb(lang: c)[[x]]", "\\verb", "\\strong{\\verbatim[[x]]}",
                                 "\\command(verb, takes: inline){ return body }\n"
                                 "\n"
                                 "Plain",
                                 "\\command(verbatim, takes: inline){ return body }\n"
                                 "\n"
                                 "Plain"};
        for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        {
            fixture f;
            litryn_document_report r;
            CHECK(create(&f, invalid[i], mode));
            const litryn_document_request request = document_request(&f);
            const litryn_result status =
                litryn_document_evaluate(litryn_allocator_system(), &request, &r);
            CHECK(not_as_written(status, &r));
            destroy(&f);
        }
    }
    return true;
}

static bool native_headings(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        /* Native \\heading needs no setup; it ends the paragraph before it and starts a new one
         * after it, wherever its lines break (LANGUAGE §12 "Paragraphs"). */
        for (size_t k = 0; k < 3; ++k)
        {
            static const char *const around[] = {"Before \\heading{Title} After",
                                                 "Before\n\\heading{Title}\nAfter",
                                                 "Before\n\n\\heading{Title}\n\nAfter"};
            fixture written;
            CHECK(create(&written, around[k], mode));
            litryn_document_report report;
            const char *paragraphs[] = {"Before", "Title", "After"};
            CHECK(document_success(&written, &report) &&
                  document_text(report.result, paragraphs, 3));
            litryn_text_itemization_view items;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(report.result)),
                      &items) == LITRYN_OK);
            CHECK(litryn_text_paragraph_of(&items, 0)->heading_level == 0 &&
                  litryn_text_paragraph_of(&items, 1)->heading_level == 1 &&
                  litryn_text_paragraph_of(&items, 2)->heading_level == 0);
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            destroy(&written);
        }
        const char *source = "Before\n\n\\heading(intro, level: 2){A \\emph{title}}\nAfter\n\n"
                             "\\heading(level: 6){Six}";
        fixture f;
        CHECK(create(&f, source, mode));
        litryn_document_report r;
        const char *expected[] = {"Before", "A title", "After", "Six"};
        CHECK(document_success(&f, &r) && document_text(r.result, expected, 4));
        litryn_text_itemization_view items;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(r.result)),
                  &items) == LITRYN_OK);
        CHECK(litryn_text_paragraph_of(&items, 0)->heading_level == 0 &&
              litryn_text_paragraph_of(&items, 1)->heading_level == 2 &&
              litryn_text_paragraph_of(&items, 2)->heading_level == 0 &&
              litryn_text_paragraph_of(&items, 3)->heading_level == 6);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
        /* The reserved name cannot be redefined by document Lua. */
        CHECK(create(&f,
                     "\\command(heading, takes: inline){ return body }\n"
                     "\n"
                     "Plain",
                     mode));
        {
            const litryn_document_request request = document_request(&f);
            CHECK(not_as_written(litryn_document_evaluate(litryn_allocator_system(), &request, &r),
                                 &r));
        }
        destroy(&f);
        /* Invalid levels, options, sites and bodies are never rendered as a heading: what
         * lowering finds stands in as its bytes, marked, and a level only realization checks is
         * refused. */
        const char *invalid[] = {"\\heading(level: 7){Bad}",
                                 "\\heading(level: 0){Bad}",
                                 "\\heading(level: 2.5){Bad}",
                                 "\\heading(level: 1, weight: red){Unknown option}",
                                 "\\heading(level: 1, level: 2){Duplicate}",
                                 "\\heading(\"x\", level: 1){String id}",
                                 "\\strong{\\heading(level: 1){Nested}}",
                                 "\\heading(level: 1){One\n\nTwo}"};
        for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        {
            CHECK(create(&f, invalid[i], mode));
            const litryn_document_request request = document_request(&f);
            const litryn_result status =
                litryn_document_evaluate(litryn_allocator_system(), &request, &r);
            const bool stands_in = status == LITRYN_OK && r.outcome == LITRYN_DOCUMENT_EVALUATED &&
                                   litryn_document_stand_in_count(r.result) != 0;
            if (!stands_in &&
                (status != LITRYN_OK || r.outcome == LITRYN_DOCUMENT_EVALUATED || r.result))
                fprintf(stderr, "heading not refused: %s (status %d outcome %d)\n", invalid[i],
                        status, r.outcome);
            CHECK(stands_in ||
                  (status == LITRYN_OK && r.outcome != LITRYN_DOCUMENT_EVALUATED && !r.result));
            if (stands_in)
                litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    }
    {
        fixture f;
        CHECK(create(&f,
                     "\\command(generatedHeading, returns: blocks){ return "
                     "doc.heading{level=3,body=doc.text('Generated')} }\n"
                     "\n"
                     "\\generatedHeading",
                     0));
        litryn_document_report r;
        CHECK(document_success(&f, &r));
        litryn_text_itemization_view items;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(r.result)),
                  &items) == LITRYN_OK &&
              items.paragraph_count == 1 &&
              litryn_text_paragraph_of(&items, 0)->heading_level == 3);
        size_t generated_bytes = 0;
        for (size_t i = 0; i < items.mapping_count; ++i)
        {
            const litryn_text_mapping m_value = litryn_text_mapping_get(&items, i);
            const litryn_text_mapping *m = &m_value;
            if (m->logical_length)
            {
                CHECK(m->owner.domain == LITRYN_FLOW_GENERATED);
                generated_bytes += m->logical_length;
            }
            else
                CHECK(m->owner.domain == LITRYN_FLOW_GENERATED ||
                      m->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA);
        }
        CHECK(generated_bytes == strlen("Generated"));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    const char *bad[] = {"\\heading(level: 0){X}",
                         "\\heading(level: 7){X}",
                         "\\heading(level: 1pt){X}",
                         "\\heading(level: 1){\\blankline()}",
                         "\\heading(level: 1){X\\blankline()}",
                         "\\heading(level: 1){A\n\nB}",
                         "\\heading(level: 1){\\heading(level: 2){Nested}}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%s", bad[i]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_request q = document_request(&f);
        litryn_document_report r;
        CHECK(not_as_written(litryn_document_evaluate(litryn_allocator_system(), &q, &r), &r));
        destroy(&f);
    }
    return true;
}

/* Each paragraph's composer is its composition's (LANGUAGE §6): a `for:` style's, a block's
 * subject's, its own option over its subject's; a nested element writing none takes no enclosing
 * block's, as no composition field passes to a nested element (VALUE_MATRIX). */
static bool paragraph_composers(void)
{
    /* Every composition field inherits through the enclosing paragraph scope, as `leading` does
     * (LANGUAGE §6 step 4): a nested heading, item, quote, block or table cell takes what its
     * own options, style and `for:` style leave unset from the nearest enclosing scope, field by
     * field; the enclosing scope's `leading` reaches exactly the same paragraphs. */
    const char *source = "\\style(basic,font-size:10pt)\n"
                         "\\document(style:basic)\n"
                         "\\page(p,width:8in,height:10in,bleed:0in)\n"
                         "\\style(heading-1, for: \\heading(level: 1),composer:line)\n"
                         "\\style(lined,composer:line)\n"
                         "\\story(s,through:[]){\\heading(level: 1){One}\n"
                         "\\block(lined){Two\n\n\\heading(level: 2){Three}}\n"
                         "\\block(lined,composer:paragraph){Four}\n"
                         "Five\n\n"
                         "\\block(leading:20pt,align:center,hyphenate:false){Six\n\n"
                         "\\heading(level: 2){Seven}\n\n"
                         "\\list{\\item{Eight}}\n\n"
                         "\\quote{Nine}\n\n"
                         "\\block(hyphenate:true){Ten\n\n\\heading(level: 3){Eleven}}\n\n"
                         "\\heading(level: 3,align:end){Twelve}\n\n"
                         "\\table{\\row{Thirteen | Fourteen}}}\n\n"
                         "Fifteen}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.result);
    const char *text[] = {"One",    "Two",      "Three",    "Four",   "Five", "Six",
                          "Seven",  "\u2022",   "Eight",    "Nine",   "Ten",  "Eleven",
                          "Twelve", "Thirteen", "Fourteen", "Fifteen"};

    enum
    {
        COUNT = sizeof(text) / sizeof(*text)
    };

    CHECK(document_text(report.result, text, COUNT));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    const litryn_composition_spec *c[COUNT];
    bool leading[COUNT];
    for (size_t i = 0; i < COUNT; ++i)
    {
        c[i] = &litryn_text_paragraph_of(&view, i)->paragraph_composition;
        leading[i] = litryn_text_paragraph_of(&view, i)->paragraph_defaults &&
                     (litryn_text_paragraph_of(&view, i)->paragraph_defaults->specified &
                      (1u << LITRYN_PUBLISHING_LEADING));
    }
    /* A `for:` style's, a block's subject's, a nested heading's from its block, a block's own
     * option over its subject's; the story's text outside any block has none of its own. */
    CHECK(c[0]->present && c[0]->composer == LITRYN_COMPOSER_LINE);
    CHECK(c[1]->present && c[1]->composer == LITRYN_COMPOSER_LINE);
    CHECK(c[2]->present && c[2]->composer == LITRYN_COMPOSER_LINE);
    CHECK(c[3]->present && c[3]->composer == LITRYN_COMPOSER_PARAGRAPH);
    CHECK(!c[4]->present && !c[15]->present && !leading[4] && !leading[15]);
    /* The centred block's fields reach each nested shape, as its leading does, a table's cells
     * (13, 14) as much as a heading; an item's marker (7) sets the item's composition and places
     * nothing of its own. */
    for (size_t i = 5; i <= 14; ++i)
    {
        CHECK(c[i]->present && leading[i] == (i != 7));
        CHECK(c[i]->composer == LITRYN_COMPOSER_PARAGRAPH && !c[i]->justify);
        CHECK(c[i]->placement ==
              (i == 12 ? LITRYN_COMPOSITION_PLACE_END : LITRYN_COMPOSITION_PLACE_CENTER));
        /* The nested block's own hyphenate reaches its heading; the rest keep the outer one. */
        CHECK(c[i]->hyphenation == (i == 10 || i == 11));
    }
    for (size_t i = 0; i < 5; ++i)
    {
        CHECK(!leading[i]);
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* Paragraph `p`'s place in a table. */
static litryn_typography_table_place table_place(const litryn_text_itemization_view *v, size_t p)
{
    return litryn_typography_table_of(v->contexts, &(litryn_typography_cursor){0},
                                      litryn_text_paragraph_get(v, p).context);
}

/* The number in its table of the row paragraph `p` stands in. */
static size_t row_number(const litryn_text_itemization_view *v, size_t p)
{
    return litryn_typography_row_number(v->contexts, &(litryn_typography_cursor){0},
                                        litryn_text_paragraph_get(v, p).context);
}

/* The place of the first paragraph of the text's `k`th table, none past the last. */
static litryn_typography_table_place nth_table(const litryn_text_itemization_view *v, size_t k)
{
    litryn_typography_table_place last = {0};
    for (size_t p = 0; p < v->paragraph_count; ++p)
    {
        const litryn_typography_table_place at = table_place(v, p);
        if (at.table && at.table != last.table && k-- == 0)
        {
            return at;
        }
        last = at;
    }
    return (litryn_typography_table_place){0};
}

/* One inheritance rule (LANGUAGE §6 step 4): a table inside a `\block` takes the block's text,
 * paragraph and composition properties as a heading there does, its cells being paragraphs of
 * the block's text; a `for: \table` style's property still wins over the block's. The table's
 * start and end indents, the block's or a list item's, place the table and stay out of its cells'
 * paragraphs. */
static bool table_inheritance(void)
{
    const char *source =
        "\\style(basic,font-size:10pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in)\n"
        "\\style(compact,font-size:8pt,leading:11pt,align:center,hyphenate:true,start-indent:20mm,"
        "end-indent:1em)\n"
        "\\style(for: \\table, hyphenate: false)\n"
        "\\story(s,through:[]){\\block(compact){Intro\n\n"
        "\\table{\\row{A | \\cell(leading: 14pt, start-indent: 2mm){B}}}}\n\n"
        "\\list{\\item{C\n\n\\table{\\row{D}}}}\n\n"
        "\\table{\\row{E}}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.result);
    const char *text[] = {"Intro", "A", "B", "\u2022", "C", "D", "E"};

    enum
    {
        COUNT = sizeof(text) / sizeof(*text)
    };

    CHECK(document_text(report.result, text, COUNT));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    const unsigned leading = 1u << LITRYN_PUBLISHING_LEADING;
    const unsigned start = 1u << LITRYN_PUBLISHING_START_INDENT;
    const unsigned end = 1u << LITRYN_PUBLISHING_END_INDENT;
    const litryn_publishing_paragraph *d[COUNT];
    const litryn_composition_spec *c[COUNT];
    litryn_quantity_length size[COUNT];
    for (size_t i = 0; i < COUNT; ++i)
    {
        d[i] = litryn_text_paragraph_of(&view, i)->paragraph_defaults;
        c[i] = &litryn_text_paragraph_of(&view, i)->paragraph_composition;
        size[i] = litryn_typography_context_at(view.typography,
                                               litryn_text_paragraph_get(&view, i).context)
                      ->values->font_size;
    }
    /* The block's size, leading and alignment reach its table's cells; the for: \table style's
     * hyphenation wins over the block's; the cell's own leading and indent over both. */
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(size[i].absolute.numerator * 72 == 8 * size[i].absolute.denominator);
        CHECK(c[i]->present && c[i]->placement == LITRYN_COMPOSITION_PLACE_CENTER);
        CHECK((d[i]->specified & leading) &&
              d[i]->lengths[LITRYN_PUBLISHING_LEADING].absolute.numerator * 72 ==
                  (i == 2 ? 14u : 11u) *
                      d[i]->lengths[LITRYN_PUBLISHING_LEADING].absolute.denominator);
        CHECK(c[i]->hyphenation == (i == 0));
    }
    /* The block's indents place its table: the cells take none, the written one its own. */
    CHECK((d[0]->specified & start) && (d[0]->specified & end));
    CHECK(!(d[1]->specified & (start | end)) && (d[2]->specified & start) &&
          !(d[2]->specified & end));
    const litryn_table *in_block = nth_table(&view, 0).table;
    const litryn_table *in_item = nth_table(&view, 1).table;
    const litryn_table *at_root = nth_table(&view, 2).table;
    CHECK(in_block && in_item && at_root);
    /* Lengths are in inches: 20mm, and 1em of the table's 8pt. */
    CHECK(in_block->indent[0].absolute.numerator * 254 ==
              in_block->indent[0].absolute.denominator * 200 &&
          in_block->indent[1].absolute.numerator * 72 ==
              8 * in_block->indent[1].absolute.denominator);
    /* An item's table stands at the item's indent (the native 0.25in step), its cell from the
     * cell's edge; a table outside the block indents nothing. */
    CHECK(in_item->indent[0].absolute.numerator * 4 == in_item->indent[0].absolute.denominator);
    CHECK(!(d[5]->specified & start));
    CHECK(!at_root->indent[0].absolute.numerator && !at_root->indent[1].absolute.numerator);
    CHECK(size[6].absolute.numerator * 72 == 10 * size[6].absolute.denominator &&
          !(d[6]->specified & leading) && c[6]->present && !c[6]->hyphenation &&
          c[6]->placement != LITRYN_COMPOSITION_PLACE_CENTER);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a table takes its text, paragraph and composition properties from what encloses it, "
         "its indents placing the table");
    return true;
}

/* A problem at `at`: refused there, or, at an option or value of a call in text, that call
 * standing as its bytes with the problem listed there (LANGUAGE "Problems and their stand-ins").
 * The caller destroys any result. */
static bool problem_at(const litryn_document_report *r, size_t at)
{
    if (!r->result)
    {
        return r->outcome != LITRYN_DOCUMENT_EVALUATED && r->has_origin && r->origin.start == at;
    }
    bool listed = false;
    for (size_t i = 0;
         r->outcome == LITRYN_DOCUMENT_EVALUATED && i < litryn_document_unknown_count(r->result);
         ++i)
    {
        const litryn_semantic_issue issue = litryn_document_unknown(r->result, i);
        listed |= issue.kind == LITRYN_SEMANTIC_CALL_IN_ERROR && issue.origin.start == at;
    }
    if (!listed)
    {
        fprintf(stderr, "expected a problem at %zu\n", at);
    }
    return listed;
}

/* problem_at with its wording: a refusal's diagnostic, or the listed problem's code's text. */
static bool problem_says(const litryn_document_report *r, size_t at, const char *says)
{
    char said[257] = {0};
    if (!r->result)
    {
        memcpy(said, r->diagnostic, r->runtime.diagnostic_length);
    }
    for (size_t k = 0; r->result && k < litryn_document_unknown_count(r->result); ++k)
    {
        const litryn_semantic_issue issue = litryn_document_unknown(r->result, k);
        if (issue.origin.start == at)
        {
            snprintf(said, sizeof(said), "%s", litryn_problem_text(issue.code));
        }
    }
    const bool ok = problem_at(r, at) && strstr(said, says);
    if (!ok)
    {
        fprintf(stderr, "outcome %d origin %d at %zu (want %zu): %s\n", (int)r->outcome,
                (int)r->has_origin, r->origin.start, at, said);
    }
    return ok;
}

/* A table cell's own options hold its paragraphs' text, paragraph and composition properties, as
 * an item's do (LANGUAGE §6 step 1, §8): its own over its `style:`, a nested block taking what
 * its own options leave unset from the cell; `span` stays the columns the cell spans, never its
 * paragraphs' `span`; a cell writing none composes as the text its table stands in, here the
 * story's; a box option the cell does not own (`box-width`) is refused where written. */
static bool cell_paragraph_options(void)
{
    const char *source =
        "\\style(basic,font-size:10pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in)\n"
        "\\style(lined,composer:line,leading:20pt)\n"
        "\\story(s,through:[]){\\table{"
        "\\row{\\cell(align: center, hyphenate: false, space-before: 4pt){A} | "
        "\\cell(style: lined){C}}\n"
        "\\row{\\cell(span: 2){B}}\n"
        "\\row{\\cell(style: lined, composer: paragraph, leading: 14pt){D} | E}\n"
        "\\row{\\cell(align: end, hyphenate: true){F\n\n\\block(hyphenate: false){G}} | "
        "H}}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.result);
    const char *text[] = {"A", "C", "B", "D", "E", "F", "G", "H"};

    enum
    {
        COUNT = sizeof(text) / sizeof(*text)
    };

    CHECK(document_text(report.result, text, COUNT));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    const litryn_composition_spec *c[COUNT];
    unsigned set[COUNT];
    for (size_t i = 0; i < COUNT; ++i)
    {
        c[i] = &litryn_text_paragraph_of(&view, i)->paragraph_composition;
        set[i] = litryn_text_paragraph_of(&view, i)->paragraph_defaults
                     ? litryn_text_paragraph_of(&view, i)->paragraph_defaults->specified
                     : 0;
    }
    CHECK(c[0]->present && c[0]->placement == LITRYN_COMPOSITION_PLACE_CENTER &&
          !c[0]->hyphenation && (set[0] & (1u << LITRYN_PUBLISHING_SPACE_BEFORE)));
    CHECK(c[1]->present && c[1]->composer == LITRYN_COMPOSER_LINE &&
          (set[1] & (1u << LITRYN_PUBLISHING_LEADING)));
    CHECK(!c[2]->present && !(set[2] & (1u << LITRYN_PUBLISHING_SPAN)));
    CHECK(c[3]->present && c[3]->composer == LITRYN_COMPOSER_PARAGRAPH &&
          (set[3] & (1u << LITRYN_PUBLISHING_LEADING)));
    /* Its own 14pt over its style's 20pt. */
    const litryn_quantity_length own =
        litryn_text_paragraph_of(&view, 3)->paragraph_defaults->lengths[LITRYN_PUBLISHING_LEADING];
    const litryn_quantity_length styled =
        litryn_text_paragraph_of(&view, 1)->paragraph_defaults->lengths[LITRYN_PUBLISHING_LEADING];
    CHECK(own.absolute.numerator * styled.absolute.denominator * 20 ==
          styled.absolute.numerator * own.absolute.denominator * 14);
    CHECK(!c[4]->present && !c[7]->present && !set[4] && !set[7]);
    CHECK(c[5]->present && c[5]->placement == LITRYN_COMPOSITION_PLACE_END && c[5]->hyphenation);
    CHECK(c[6]->present && c[6]->placement == LITRYN_COMPOSITION_PLACE_END && !c[6]->hyphenation);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* A row's style (a header row's, the table's `header-style`) reaches its cells as their
     * enclosing scope; a cell's own option comes before it. */
    const char *rows = "\\style(basic,font-size:10pt)\n"
                       "\\document(style:basic)\n"
                       "\\page(p,width:8in,height:10in,bleed:0in)\n"
                       "\\style(head,align:end)\n"
                       "\\style(body,align:center)\n"
                       "\\story(s,through:[]){\\table(header-rows: 1, header-style: head){"
                       "\\row{P | \\cell(align: start){Q}}\n"
                       "\\row(style: body){R | \\cell(align: justify){S}}}}\n";
    CHECK(create(&f, rows, 0));
    graph = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.result);
    const char *cells[] = {"P", "Q", "R", "S"};
    CHECK(document_text(report.result, cells, 4));
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    CHECK(litryn_text_paragraph_of(&view, 0)->paragraph_composition.placement ==
          LITRYN_COMPOSITION_PLACE_END);
    CHECK(litryn_text_paragraph_of(&view, 1)->paragraph_composition.placement ==
          LITRYN_COMPOSITION_PLACE_START);
    CHECK(litryn_text_paragraph_of(&view, 2)->paragraph_composition.placement ==
          LITRYN_COMPOSITION_PLACE_CENTER);
    CHECK(litryn_text_paragraph_of(&view, 3)->paragraph_composition.justify);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    const char *refused = "\\page(p,width:8in,height:10in,bleed:0in)\n"
                          "\\story(s,through:[]){\\table{\\row{\\cell(box-width: text){A} | B}}}\n";
    CHECK(create(&f, refused, 0));
    graph = (litryn_publishing_report){0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          problem_at(&report, (size_t)(strstr(refused, "box-width") - refused)));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    destroy(&f);
    litryn_publishing_report_destroy(&graph);

    /* A paragraph box stands in a cell (LANGUAGE "Where blocks stand"), but not in one turned a
     * quarter, where it is a problem at its block. */
    static const char *const boxed[] = {
        "\\style(tint,fill:(r:1,g:2,b:3))\n\\page(p,width:8in,height:10in,bleed:0in)\n"
        "\\story(s,through:[]){\\table{\\row{\\cell{\\block(tint){A}} | B}}}\n",
        "\\style(tint,fill:(r:1,g:2,b:3))\n\\page(p,width:8in,height:10in,bleed:0in)\n"
        "\\story(s,through:[]){\\table{\\row{\\cell(rotation:90deg){\\block(tint){A}} | B}}}\n"};
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(create(&f, boxed[k], 0));
        graph = (litryn_publishing_report){0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        request = document_request(&f);
        request.document.publishing = graph.result;
        request.document.story = 0;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        CHECK(k ? problem_at(&report, (size_t)(strstr(boxed[k], "\\block") - boxed[k]))
                : report.result != NULL);
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        destroy(&f);
        litryn_publishing_report_destroy(&graph);
    }
    return true;
}

/* A Lua-made block's body is block text (LANGUAGE §9, `takes: blocks`): an authored heading,
 * block, list, quote and table forwarded into doc.block, and a heading and block made inside a made
 * block, stand there as in a \block, and inherit through the made scopes as through written ones.
 * The oracle is the same text written with \block in place of each made block: every paragraph's
 * text, composition and paragraph fields are equal. */
static bool lua_block_scopes(void)
{
    static const char preamble[] =
        "\\style(basic,font-size:10pt)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in)\n"
        "\\style(lined,leading:20pt,hyphenate:false)\n"
        "\\artwork(chart){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in)}\n"
        "\\command(boxed, takes: blocks, returns: blocks){ return doc.block{style = 'lined', "
        "composer = 'line', align = 'center', body = doc.forward(body)} }\n"
        "\\command(twice, takes: blocks, returns: blocks){ return doc.block{align = 'end', "
        "body = doc.block{hyphenate = true, body = doc.content{doc.heading{level = 3, body = "
        "'Made'}, doc.forward(body)}}} }\n";
    static const char *const bodies[2] = {
        "\\story(s,through:[]){One\n\n"
        "\\boxed{Two\n\n\\heading(level: 2){Three}\n\n\\block(align: start){Four}\n\n"
        "\\list{\\item{Five}}\n\n\\quote{Six}\n\n\\table{\\row{Seven | Eight}}\n\n"
        "\\figure{\\group(width: 1in, height: 0.5in){\\chart}\\caption{Pictured}}\n\n"
        "\\equation{x}}\n\n"
        "\\twice{Nine\n\n\\heading(level: 2,composer:line){Ten}}\n\n"
        "Eleven}\n",
        "\\story(s,through:[]){One\n\n"
        "\\block(lined,composer:line,align:center){Two\n\n\\heading(level: 2){Three}\n\n"
        "\\block(align: start){Four}\n\n"
        "\\list{\\item{Five}}\n\n\\quote{Six}\n\n\\table{\\row{Seven | Eight}}\n\n"
        "\\figure{\\group(width: 1in, height: 0.5in){\\chart}\\caption{Pictured}}\n\n"
        "\\equation{x}}\n\n"
        "\\block(align:end){\\block(hyphenate:true){\\heading(level: 3){Made}\n\nNine\n\n"
        "\\heading(level: 2,composer:line){Ten}}}\n\n"
        "Eleven}\n"};
    /* A figure's picture is an empty line of its own (9), its caption's number generated (10);
     * an equation is its object after a tab (11). */
    const char *text[] = {"One",  "Two",   "Three", "Four",  "\u2022",   "Five",
                          "Six",  "Seven", "Eight", "",      "Pictured", "\t\uFFFC",
                          "Made", "Nine",  "Ten",   "Eleven"};

    enum
    {
        COUNT = sizeof(text) / sizeof(*text)
    };

    litryn_composition_spec spec[2][COUNT];
    litryn_publishing_paragraph fields[2][COUNT];
    unsigned level[2][COUNT];
    for (unsigned made = 0; made < 2; ++made)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%s%s", preamble, bodies[made]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        request.document.story = 0;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (!report.result)
            fprintf(stderr, "lua block scopes %u: document=%u realization=%u typography=%u\n", made,
                    report.outcome, report.realization.outcome,
                    report.realization.typography_outcome);
        CHECK(report.result && document_text(report.result, text, COUNT));
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK);
        for (size_t i = 0; i < COUNT; ++i)
        {
            spec[made][i] = litryn_text_paragraph_of(&view, i)->paragraph_composition;
            fields[made][i] = litryn_text_paragraph_of(&view, i)->paragraph_defaults
                                  ? *litryn_text_paragraph_of(&view, i)->paragraph_defaults
                                  : (litryn_publishing_paragraph){0};
            level[made][i] = litryn_text_paragraph_of(&view, i)->heading_level;
        }
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    const unsigned leading = 1u << LITRYN_PUBLISHING_LEADING;
    for (size_t i = 0; i < COUNT; ++i)
    {
        const litryn_composition_spec *a = &spec[0][i], *b = &spec[1][i];
        CHECK(a->present == b->present && a->composer == b->composer && a->justify == b->justify &&
              a->placement == b->placement && a->hyphenation == b->hyphenation &&
              level[0][i] == level[1][i] && fields[0][i].specified == fields[1][i].specified &&
              !memcmp(&fields[0][i].lengths[LITRYN_PUBLISHING_LEADING],
                      &fields[1][i].lengths[LITRYN_PUBLISHING_LEADING],
                      sizeof(fields[0][i].lengths[LITRYN_PUBLISHING_LEADING])));
    }
    const litryn_composition_spec *c = spec[0];
    /* The made block's composition and its style's leading reach each nested shape (its item's
     * marker, 4, places nothing of its own; the nested block's own alignment wins), a figure's
     * caption, an equation and a table's cells (7, 8) included (an equation places itself by its
     * tabs, from the start). */
    CHECK(!c[0].present && !c[15].present && !(fields[0][0].specified & leading));
    for (size_t i = 1; i <= 11; ++i)
    {
        CHECK(c[i].present && c[i].composer == LITRYN_COMPOSER_LINE && !c[i].hyphenation &&
              c[i].placement == (i == 3 || i == 11 ? LITRYN_COMPOSITION_PLACE_START
                                                   : LITRYN_COMPOSITION_PLACE_CENTER) &&
              ((fields[0][i].specified & leading) != 0) == (i != 4));
    }
    CHECK(level[0][2] == 2);
    /* A heading made in a made block, and the authored text forwarded beside it, take both made
     * scopes, the nearer first; the forwarded heading's own composer wins. */
    for (size_t i = 12; i <= 14; ++i)
    {
        CHECK(c[i].present && c[i].hyphenation && c[i].placement == LITRYN_COMPOSITION_PLACE_END &&
              c[i].composer == (i == 14 ? LITRYN_COMPOSER_LINE : LITRYN_COMPOSER_PARAGRAPH));
    }
    CHECK(level[0][12] == 3 && level[0][14] == 2);
    puts("PASS a Lua-made block's body is block text: written and made headings, blocks, lists, "
         "quotes, tables, figures and equations stand in it and inherit through made scopes as "
         "through \\block");
    return true;
}

/* A heading's `for:` style sets what it names; the native heading look (bold, a size factor,
 * keep-with-next) fills only what it leaves unset (LANGUAGE §6), and only at its level. */
static bool heading_styles(void)
{
    const char *source = "\\style(basic,font-size:10pt)\n"
                         "\\document(style:basic)\n"
                         "\\page(p,width:8in,height:10in,bleed:0in)\n"
                         "\\style(heading-1, for: \\heading(level: 1),font-size:30pt,italic:true)\n"
                         "\\story(s,through:[]){\\heading(top, level: 1){One}\n"
                         "\\heading(level: 2){Two}\n"
                         "Body.}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
    if (!report.result)
        fprintf(stderr, "heading styles: document=%u realization=%u typography=%u\n",
                report.outcome, report.realization.outcome, report.realization.typography_outcome);
    CHECK(report.result);
    const char *text[] = {"One", "Two", "Body."};
    CHECK(document_text(report.result, text, 3));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    CHECK(litryn_text_paragraph_of(&view, 0)->heading_level == 1 &&
          litryn_text_paragraph_of(&view, 1)->heading_level == 2 &&
          litryn_text_paragraph_of(&view, 2)->heading_level == 0);
    CHECK(litryn_text_paragraph_of(&view, 0)->paragraph_defaults->keep_with_next &&
          litryn_text_paragraph_of(&view, 1)->paragraph_defaults->keep_with_next &&
          !litryn_text_paragraph_of(&view, 2)->paragraph_defaults->keep_with_next);
    litryn_typography_context one, two;
    CHECK(litryn_typography_get_context(
              view.typography,
              litryn_text_item_get(&view, litryn_text_paragraph_get(&view, 0).first_item).context,
              &one) == LITRYN_OK);
    CHECK(litryn_typography_get_context(
              view.typography,
              litryn_text_item_get(&view, litryn_text_paragraph_get(&view, 1).first_item).context,
              &two) == LITRYN_OK);
    /* Declared: 30pt italic, and bold from the native look it leaves unset. Level 2 has no style:
     * bold, 5/4 of 10pt. */
    CHECK(one.values->font_size.absolute.numerator == 5 &&
          one.values->font_size.absolute.denominator == 12 &&
          one.values->style == LITRYN_TYPOGRAPHY_ITALIC &&
          one.values->weight == LITRYN_TYPOGRAPHY_BOLD);
    CHECK(two.values->font_size.absolute.numerator == 25 &&
          two.values->font_size.absolute.denominator == 144 &&
          two.values->weight == LITRYN_TYPOGRAPHY_BOLD);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a heading's for: style sets what it names; the native look fills the rest");
    return true;
}

static bool publishing_named_styles(void)
{
    const char *bodies[] = {("\\format(accent,font-size:24pt){A\\format(base){B}}"
                             "\\format(accent){C}\\format(accent, font-size:10pt){D}E"),
                            "\\format(missing){A}",
                            "\\format(\"base\"){A}",
                            "\\format(accent, base){A}",
                            "\\format(base,unknown:true){A}",
                            "A"};
    for (size_t test = 0; test < sizeof(bodies) / sizeof(*bodies); ++test)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source),
                       "\\style(basic,font-size:10pt)\n"
                       "\\document(style:basic)\n"
                       "\\page(p,width:8in,height:10in,bleed:0in)\n"
                       "\\story(lede,through:[]){%s%s%s}\n"
                       "\\style(base,font-size:12pt,font-weight:700)\n"
                       "\\style(accent,base:base,font-size:18pt,font-weight:400,italic:true)\n"
                       "\\style(relative,base:base,font-size:2em)\n",
                       test == 5 ? "\\block(relative){" : "", bodies[test],
                       test == 5 ? "}" : "") > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK);
        if (test == 3)
        {
            /* Two subjects are already malformed authored Content, which stands in as its
             * bytes, marked; a subject that is a string (test 2) lowers, and evaluation refuses
             * it where a style name belongs. */
            CHECK(graph.result);
            litryn_document_request request = document_request(&f);
            request.document.publishing = graph.result;
            litryn_document_report report;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) ==
                      LITRYN_OK &&
                  report.outcome == LITRYN_DOCUMENT_EVALUATED &&
                  litryn_document_stand_in_count(report.result) == 1);
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
            continue;
        }
        CHECK(graph.result);
        litryn_document_request request = document_request(&f);
        request.baseline.font_size.absolute.numerator = 1;
        request.baseline.font_size.absolute.denominator = 6;
        request.document.publishing = graph.result;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (test && test < 5)
        {
            CHECK(not_as_written(LITRYN_OK, &report));
        }
        else if (test == 5)
        {
            CHECK(report.result);
            litryn_text_itemization_view view;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(report.result)),
                      &view) == LITRYN_OK);
            CHECK(view.utf8_length == 1 && *text_at(&view, 0) == 'A');
            litryn_typography_context context;
            CHECK(litryn_typography_get_context(view.typography,
                                                litryn_text_item_get(&view, 0).context,
                                                &context) == LITRYN_OK);
            /* 2em of authored document 10pt, not 2em of the engine's default. */
            CHECK(context.values->font_size.absolute.numerator == 5 &&
                  context.values->font_size.absolute.denominator == 18 &&
                  context.values->weight == LITRYN_TYPOGRAPHY_BOLD);
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
        }
        else
        {
            if (!report.result)
                fprintf(stderr,
                        "named style: document=%u assembly=%u realization=%u typography=%u "
                        "property=%u\n",
                        report.outcome, report.assembly.outcome, report.realization.outcome,
                        report.realization.typography_outcome, report.realization.property);
            CHECK(report.result);
            const char *text[] = {"ABCDE"};
            CHECK(document_text(report.result, text, 1));
            litryn_text_itemization_view view;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(report.result)),
                      &view) == LITRYN_OK);
            const unsigned numerators[] = {1, 1, 1, 5, 5}, denominators[] = {3, 6, 4, 36, 36};
            size_t seen = 0;
            for (size_t i = 0; i < view.item_count; ++i)
            {
                const litryn_text_item item_value = litryn_text_item_get(&view, i);
                const litryn_text_item *item = &item_value;
                if (item->kind != LITRYN_TEXT_ITEM_TEXT)
                    continue;
                litryn_typography_context context;
                CHECK(litryn_typography_get_context(view.typography, item->context, &context) ==
                      LITRYN_OK);
                for (size_t j = 0; j < item->logical_length; ++j)
                {
                    const unsigned ch = *text_at(&view, item->logical_start + j);
                    CHECK(ch >= 'A' && ch <= 'E');
                    const size_t at = ch - 'A';
                    CHECK(context.values->font_size.absolute.numerator == numerators[at] &&
                          context.values->font_size.absolute.denominator == denominators[at]);
                    CHECK((context.values->weight == LITRYN_TYPOGRAPHY_BOLD) == (ch == 'B'));
                    CHECK((context.values->style == LITRYN_TYPOGRAPHY_ITALIC) == (ch != 'E'));
                    if (ch == 'B' || ch == 'C')
                        CHECK(context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
                                  LITRYN_TYPOGRAPHY_NAMED_STYLE &&
                              context.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].contribution ==
                                  LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION);
                    ++seen;
                }
            }
            CHECK(seen == 5);
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
        }
        if (test == 0 || test == 5)
        {
            test_allocator_state memory = {0};
            CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                      LITRYN_OK &&
                  report.result);
            const size_t attempts = memory.attempts;
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            CHECK(!memory.live_count && !memory.metadata_error);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory = (test_allocator_state){.fail_on_attempt = fail};
                litryn_document_report marker = {.outcome = LITRYN_DOCUMENT_ASSEMBLY};
                report = marker;
                CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                      LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(!memcmp(&report, &marker, sizeof(report)) && !memory.live_count &&
                      !memory.metadata_error);
            }
        }
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS reached named presentation: inheritance, local override, exact quantities and "
         "refusals");
    return true;
}

/* All calls with no place where they stand, at this byte when one is given. Lowering already
 * knows where only inline text belongs, before any text is evaluated. */
static bool misplaced_calls(const fixture *f, size_t at, size_t expected)
{
    size_t refused = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &h);)
    {
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f->authored, h, &info) == LITRYN_OK);
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            CHECK(litryn_authored_result_issue(f->authored, h, k, &issue) == LITRYN_OK);
            if (issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
                issue.code == LITRYN_AUTHORED_LOWERING_PLACE)
            {
                CHECK(issue.has_origin && (at == SIZE_MAX || issue.origin.start == at));
                ++refused;
            }
        }
    }
    CHECK(refused == expected);
    return true;
}

static bool publishing_paragraph_styles(void)
{
    const char *bodies[] = {"A\n\n\\block(accent){B\\emph{C}\n\nD}\nE",
                            "\\block(accent){A}\n\\block(accent){B}",
                            "\\block(accent){\\blankline()}\nZ",
                            "\\echo{\\block(accent){A}}B",
                            "\\block(accent){\\gen}\nB",
                            "\\block(accent){\\head{Title}}\nB",
                            "\\block(accent){A}\n\\heading{T}\nB",
                            "\\block(accent){\\heading{Title}}\nB",
                            "\\block(accent){A} \\heading{T}",
                            "\\head{\\block(accent){Title}}",
                            "\\block(missing){A}",
                            "\\format(accent,paragraph:base){A}",
                            "\\block(\"accent\"){A}"};
    /* A \\block ends the paragraph before it and starts a new one after it, so a heading may stand
     * on the next line or on the block's own (LANGUAGE §12 "Paragraphs"). A \\block forwarded by a
     * command stands alone in the command's body, as a forwarded heading does, whatever follows
     * the call. A heading made in a block is its own paragraph scope as one written there is
     * (cases 5 and 7): it takes the block's paragraph fields and keeps its own keep-with-next. */
    const char *expected[][4] = {
        {"A", "BC", "D", "E"}, {"A", "B"},      {"", "Z"},      {"A", "B"}, {"X", "Y", "B"},
        {"Title", "B"},        {"A", "T", "B"}, {"Title", "B"}, {"A", "T"}};
    const size_t counts[] = {4, 2, 2, 2, 3, 2, 3, 2, 2};
    const unsigned masks[] = {6, 3, 1, 1, 3, 1, 1, 1, 1};
    for (size_t test = 0; test < sizeof(bodies) / sizeof(*bodies); ++test)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source),
                       "\\style(basic,font-size:10pt)\n"
                       "\\document(style:basic)\n"
                       "\\page(p,width:8in,height:10in,bleed:0in)\n"
                       "\\story(s,through:[]){%s}\n"
                       "\\style(base,font-size:12pt,leading:26pt,space-before:3pt,composer:line)\n"
                       "\\style(accent,base:base,font-weight:700,space-after:7pt)\n"
                       "\\command(echo, takes: inline){ return doc.forward(body) }\n"
                       "\\command(gen){ return doc.text('X\\n\\nY') }\n"
                       "\\command(head, takes: inline, returns: blocks){ return "
                       "doc.heading{level=1,body=doc.forward(body)} }\n",
                       bodies[test]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        const litryn_result graph_status = litryn_publishing_build_libraries(
            litryn_allocator_system(), f.source, source_id, f.authored, NULL, NULL, &graph);
        if (test >= sizeof(counts) / sizeof(*counts) && graph_status == LITRYN_OK && !graph.result)
        {
            destroy(&f); /* An invalid scope may already refuse the publication. */
            continue;
        }
        if (graph_status != LITRYN_OK || !graph.result)
        {
            fprintf(stderr, "graph refused test=%zu outcome=%d\n", test, (int)graph.outcome);
        }
        CHECK(graph_status == LITRYN_OK && graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        litryn_publishing_view graph_view;
        CHECK(litryn_publishing_get(graph.result, &graph_view) == LITRYN_OK);
        if (test >= sizeof(counts) / sizeof(*counts) && graph_view.problem_count)
        {
            /* A call not in its form stands in in the graph: what holds it is left out. */
            CHECK(report.outcome == LITRYN_DOCUMENT_EVALUATED);
            litryn_document_destroy(report.result);
        }
        else if (test >= sizeof(counts) / sizeof(*counts))
        {
            CHECK(not_as_written(LITRYN_OK, &report));
        }
        else
        {
            if (!report.result)
                fprintf(stderr,
                        "paragraph style test=%zu document=%u realization=%u typography=%u\n", test,
                        report.outcome, report.realization.outcome,
                        report.realization.typography_outcome);
            CHECK(report.result && document_text(report.result, expected[test], counts[test]));
            litryn_text_itemization_view v;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(report.result)),
                      &v) == LITRYN_OK);
            for (size_t pi = 0; pi < v.paragraph_count; ++pi)
            {
                const litryn_text_paragraph para_at = litryn_text_paragraph_get(&v, pi);
                const litryn_text_paragraph *para = &para_at;
                const litryn_publishing_paragraph *p = para->record->paragraph_defaults;
                CHECK(para->record->heading_level ==
                      ((test == 5 && pi == 0) || ((test == 6 || test == 8) && pi == 1) ||
                               (test == 7 && pi == 0)
                           ? 1u
                           : 0u));
                if (masks[test] & (1u << pi))
                {
                    /* A heading's built-in look: keep-with-next, no first indent and balanced
                     * lines. */
                    const unsigned keep = para->record->heading_level
                                              ? 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT |
                                                    1u << LITRYN_PUBLISHING_FIRST_INDENT |
                                                    1u << LITRYN_PUBLISHING_BALANCE_LINES
                                              : 0u;
                    CHECK(p->specified == (7u | keep) &&
                          p->lengths[LITRYN_PUBLISHING_LEADING].absolute.numerator == 13 &&
                          p->lengths[LITRYN_PUBLISHING_LEADING].absolute.denominator == 36 &&
                          p->lengths[LITRYN_PUBLISHING_SPACE_BEFORE].absolute.numerator == 1 &&
                          p->lengths[LITRYN_PUBLISHING_SPACE_BEFORE].absolute.denominator == 24 &&
                          p->lengths[LITRYN_PUBLISHING_SPACE_AFTER].absolute.numerator == 7 &&
                          p->lengths[LITRYN_PUBLISHING_SPACE_AFTER].absolute.denominator == 72);
                }
                else if (para->record->heading_level != 0 && (test == 6 || test == 8))
                {
                    /* A native heading after the block keeps its own native keep-with-next and
                     * first indent and balanced lines and nothing of the block's style. */
                    CHECK(p->specified == (1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT |
                                           1u << LITRYN_PUBLISHING_FIRST_INDENT |
                                           1u << LITRYN_PUBLISHING_BALANCE_LINES));
                }
                else
                    CHECK(!p->specified);
            }
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            if (!test)
            {
                test_allocator_state memory = {0};
                CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                          LITRYN_OK &&
                      report.result);
                const size_t attempts = memory.attempts;
                litryn_document_destroy(report.result);
                litryn_document_report_release(&report);
                for (size_t fail = 1; fail <= attempts; ++fail)
                {
                    memory.fail_on_attempt = memory.attempts + fail;
                    litryn_document_report marker = {.outcome = LITRYN_DOCUMENT_ASSEMBLY};
                    report = marker;
                    CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request,
                                                   &report) == LITRYN_ERROR_OUT_OF_MEMORY &&
                          !memcmp(&report, &marker, sizeof(report)) && !memory.live_count &&
                          !memory.metadata_error);
                }
            }
        }
        CHECK(preamble_source(&f, source, 0));
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    /* A \\block ends the paragraph before it and starts a new one after it, wherever its lines
     * break (LANGUAGE §12 "Paragraphs"): text before it on its line or an earlier one, or after it
     * on its line, is no problem. Only one inside a formatting command, whose body is inline
     * text, is refused at the block as it is lowered, and stands in for itself. */
    const char *inside[] = {"A\\block(accent){B}",
                            "\\block(accent){B}E",
                            "A\n\\block(accent){B}\nE",
                            "\\block(accent){A}\\block(accent){B}",
                            "\\block(accent){\\blankline()}Z",
                            "\\block{A\n\\block(accent){B}}",
                            "\\emph{\\block(accent){B}}"};
    for (size_t test = 0; test < sizeof(inside) / sizeof(*inside); ++test)
    {
        char source[1024];
        CHECK(snprintf(source, sizeof(source),
                       "\\page(p,width:8in,height:10in,bleed:0in)\n"
                       "\\story(s,through:[]){%s}\n"
                       "\\style(accent,font-weight:700,space-after:7pt)\n",
                       inside[test]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        const char *at = strstr(source, "\\block(accent)");
        const size_t refused = test == 6;
        CHECK(misplaced_calls(&f, at ? (size_t)(at - source) : SIZE_MAX, refused));
        /* Each refused block stands in as its bytes, marked; the rest is read as written. */
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (report.outcome != LITRYN_DOCUMENT_EVALUATED ||
            litryn_document_stand_in_count(report.result) != refused)
            fprintf(stderr, "block inside a paragraph test=%zu outcome %d\n", test,
                    (int)report.outcome);
        CHECK(report.outcome == LITRYN_DOCUMENT_EVALUATED &&
              litryn_document_stand_in_count(report.result) == refused);
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS explicit named paragraph scopes: boundaries, inheritance, forwarding, "
         "generated/empty flow and refusal; a \\block among text ends its paragraph, and one "
         "inside a "
         "formatting command stands in at the block");
    return true;
}

static bool publishing_page_numbers(void)
{
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        const bool reversed = mode == 1;
        char source[2048];
        const int n = snprintf(
            source, sizeof(source),
            "\\page(%s,width:8in,height:10in,bleed:0in,decorations:[base])\n"
            "\\page(%s,width:8in,height:10in,bleed:0in,decorations:[base])\n"
            "\\story(s,through:[]){\\folio}\n"
            "\\artwork(base){\\frame(footer,x:1in,y:8in,width:2in,height:1in){Page "
            "\\folio}}\n"
            "%s",
            reversed ? "q" : "p", reversed ? "p" : "q",
            mode == 2 ? "" : "\\command(folio){ return doc.content({doc.page_number()}) }\n");
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request q = document_request(&f);
        q.document.publishing = graph.result;
        for (size_t story = mode == 3 ? 0 : 1; story < (mode == 3 ? 1u : 3u); ++story)
        {
            q.document.story = story;
            litryn_document_report r;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            if (mode == 2)
            {
                /* Undeclared, `\\folio` stands in as its bytes, marked (LANGUAGE "Problems and
                 * their stand-ins"). */
                const char *expected[] = {"Page \\folio"};
                CHECK(r.outcome == LITRYN_DOCUMENT_EVALUATED && r.result &&
                      document_text(r.result, expected, 1) &&
                      litryn_document_stand_in_count(r.result) == 1);
                litryn_document_destroy(r.result);
                litryn_document_report_release(&r);
            }
            else if (mode == 3)
            {
                /* In a story's own text the call is a page field, as `\\page-number` there is;
                 * with no page table to settle it against, typography refuses it, and the call
                 * stands as its bytes, listed (LANGUAGE "Problems and their stand-ins"). */
                CHECK(r.outcome == LITRYN_DOCUMENT_EVALUATED &&
                      litryn_document_unknown_count(r.result) == 1);
                const litryn_semantic_issue issue = litryn_document_unknown(r.result, 0);
                CHECK(issue.kind == LITRYN_SEMANTIC_CALL_IN_ERROR &&
                      issue.origin.start == (size_t)(strstr(source, "{\\folio}") - source) + 1);
                litryn_document_destroy(r.result);
                litryn_document_report_release(&r);
            }
            else
            {
                const char *expected[] = {story == 1 ? "Page 1" : "Page 2"};
                CHECK(r.result && document_text(r.result, expected, 1));
                litryn_document_identity identity;
                CHECK(litryn_document_get_identity(r.result, &identity) == LITRYN_OK);
                /* The text the page repeats, whichever page shows it. */
                CHECK(!strcmp(identity.story_id, "/base/footer"));
                litryn_document_destroy(r.result);
                litryn_document_report_release(&r);
            }
        }
        if (!mode)
        {
            test_allocator_state memory = {0};
            litryn_document_report r;
            CHECK(litryn_document_evaluate(test_allocator_make(&memory), &q, &r) == LITRYN_OK &&
                  r.result);
            const size_t attempts = memory.attempts;
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            CHECK(!memory.live_count && !memory.metadata_error);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory = (test_allocator_state){.fail_on_attempt = fail};
                const litryn_document_report marker = {.outcome = LITRYN_DOCUMENT_ASSEMBLY};
                r = marker;
                CHECK(litryn_document_evaluate(test_allocator_make(&memory), &q, &r) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      !memcmp(&r, &marker, sizeof(r)) && !memory.live_count &&
                      !memory.metadata_error);
            }
            /* The document's native allowance caps the call, which stops at its second
             * operation. */
            q.limits.native_operations = 1;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
                  !r.result && r.outcome == LITRYN_DOCUMENT_LIMIT &&
                  r.limit == LITRYN_DOCUMENT_LIMIT_NATIVE);
            litryn_document_report_release(&r);
        }
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    return true;
}

static bool publishing_stories(void)
{
    const char source[] = "\\style(basic, font-size:12pt,language:\"en-GB\", align:justify)\n"
                          "\\document(style: basic)\n"
                          "\\page(p,width:8in,height:10in,bleed:0in)\n"
                          "\\story(first,through:[]){A \\strong{story}. \\hello}\n"
                          "\\story(second,through:[]){Separate.}\n"
                          "\\story(blank,through:[]){}\n"
                          "\\command(hello){ return doc.emph{body=doc.text('Generated.')} }\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report model = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &model) == LITRYN_OK &&
          model.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request request = document_request(&f);
    litryn_document_report report;
    /* Without its graph, root declarations are unknown calls standing in as their bytes, marked:
     * never run, never silently ignored. */
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED &&
          litryn_document_stand_in_count(report.result) == 4);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    request.document.publishing = model.result;
    for (size_t story = 0; story < 3; ++story)
    {
        request.document.story = story;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (report.outcome != LITRYN_DOCUMENT_EVALUATED)
            fprintf(stderr, "story %zu refused: document %u, assembly %u, realization %u\n", story,
                    report.outcome, report.assembly.outcome, report.realization.outcome);
        CHECK(report.outcome == LITRYN_DOCUMENT_EVALUATED && report.result);
        /* An empty story realizes its one transient caret line. */
        const char *expected[] = {story == 0   ? "A story. Generated."
                                  : story == 1 ? "Separate."
                                               : ""};
        CHECK(document_text(report.result, expected, 1));
        CHECK(litryn_document_call_count(report.result) == (story == 0 ? 1u : 0u));
        litryn_document_identity identity;
        CHECK(litryn_document_get_identity(report.result, &identity) == LITRYN_OK &&
              !strcmp(identity.story_id, story == 0   ? "first"
                                         : story == 1 ? "second"
                                                      : "blank"));
        litryn_composition_spec composition;
        CHECK(litryn_document_composition(report.result, &composition) == LITRYN_OK &&
              composition.present);
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
    }
    request.document.story = 0;
    test_allocator_state memory = {0};
    CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED);
    const size_t attempts = memory.attempts;
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    CHECK(!memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory = (test_allocator_state){.fail_on_attempt = fail};
        litryn_document_report untouched = {.outcome = LITRYN_DOCUMENT_ASSEMBLY};
        report = untouched;
        CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!memcmp(&report, &untouched, sizeof(report)) && !memory.live_count &&
              !memory.metadata_error);
    }
    /* An ordinal is never enough: another same-byte authored/source owner
     * cannot borrow the graph's handles, even at the same source revision. */
    fixture other;
    CHECK(create(&other, source, 0));
    request = document_request(&other);
    request.document.publishing = model.result;
    litryn_document_report sentinel = {.outcome = LITRYN_DOCUMENT_ASSEMBLY};
    report = sentinel;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&report, &sentinel, sizeof(report)));
    destroy(&other);
    litryn_publishing_report_destroy(&model);
    destroy(&f);
    puts("PASS explicit selected stories: root setup, generated Content, exact owner, blank story "
         "and no prose fallback");
    return true;
}

/* The declaration is the signature and its braces the body: nothing runs before a call, and the
 * body sees its inputs as locals. */
static bool declared_commands(void)
{
    static const char declared[] =
        "\\command(note, inputs: (kind: \\choice([info, warn]), level: integer, font-size: 6pt),\n"
        "  subject: kind, takes: inline){\n"
        "  local mark = kind .. ': '\n"
        "  return doc.content({doc.text(mark), body})\n"
        "}\n"
        "\\command(level-of, inputs: (level: integer)){ doc.show(level) }\n"
        "\\command(greeting){ return 'Hello' }\n";
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source),
                       "%s\nA \\note(warn, level: 2){x} and \\note(level: 1){y}, \\level-of(level: "
                       "3), \\greeting.",
                       declared) > 0);
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            fixture f;
            CHECK(create(&f, source, mode));
            litryn_document_report r;
            CHECK(document_success(&f, &r));
            const char *expected[] = {"A warn: x and info: y, 3, Hello."};
            CHECK(document_text(r.result, expected, 1) && !r.has_origin);
            CHECK(r.work.preparations == 1 && r.work.callbacks == 4);
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    }

    /* Declaration refusals: located at the declaration, before any Lua runs (the helpers would
     * loop). */
    const struct
    {
        const char *declaration;
        litryn_command_manifest_outcome outcome;
    } refused[] = {
        {"\\command(lua){ return nil }", LITRYN_COMMAND_MANIFEST_NAME},
        {"\\command(index){ return nil }", LITRYN_COMMAND_MANIFEST_NAME},
        {"\\command(note){ return nil }\n\\command(note){ return nil }",
         LITRYN_COMMAND_MANIFEST_DUPLICATE},
        {"\\command(note, inputs: (end: 1)){ return nil }", LITRYN_COMMAND_MANIFEST_NAME},
        {"\\command(note, inputs: (body: 1)){ return nil }", LITRYN_COMMAND_MANIFEST_NAME},
        {"\\command(note, inputs: (n: [1, (a: 2)])){ return nil }", LITRYN_COMMAND_MANIFEST_VALUE},
        {"\\command(note, inputs: (n: \\choice(left))){ return nil }",
         LITRYN_COMMAND_MANIFEST_VALUE},
        {"\\command(note, subject: missing){ return nil }", LITRYN_COMMAND_MANIFEST_SCHEMA},
        {"\\command(note, takes: lots){ return nil }", LITRYN_COMMAND_MANIFEST_VALUE},
        {"\\command(note, returns: frames){ return nil }", LITRYN_COMMAND_MANIFEST_VALUE},
        {"\\command(note, inputs: (n: 1), value: n * x)", LITRYN_COMMAND_MANIFEST_VALUE},
        {"\\command(note)", LITRYN_COMMAND_MANIFEST_STRUCTURE},
        {"\\command(inputs: (a: 1)){ return nil }", LITRYN_COMMAND_MANIFEST_STRUCTURE},
        {"\\command(note, colour: red){ return nil }", LITRYN_COMMAND_MANIFEST_UNKNOWN_FIELD},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char source[1024];
        static const char helpers[] = "\\lua{while true do end}\n";
        CHECK(snprintf(source, sizeof(source), "%s%s\nProse.", helpers, refused[i].declaration) >
              0);
        fixture f;
        CHECK(create(&f, source, 0));
        const litryn_document_request q = document_request(&f);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        if (r.outcome != LITRYN_DOCUMENT_MANIFEST || r.manifest != refused[i].outcome)
            fprintf(stderr, "refused %zu outcome %d manifest %d: %.*s\n", i, r.outcome, r.manifest,
                    (int)r.runtime.diagnostic_length, r.diagnostic);
        CHECK(r.outcome == LITRYN_DOCUMENT_MANIFEST && r.result == NULL &&
              r.manifest == refused[i].outcome && r.has_origin &&
              r.origin.start >= sizeof(helpers) - 1 && r.work.preparations == 0 &&
              r.runtime.diagnostic_length != 0);
        destroy(&f);
    }
    {
        /* Without helpers there is no root \lua: the commands alone prepare and run. */
        fixture f;
        CHECK(create(&f, "\\command(note, takes: inline){ return body }\nA \\note{b}.", 0));
        litryn_document_report r;
        CHECK(document_success(&f, &r));
        const char *expected[] = {"A b."};
        CHECK(document_text(r.result, expected, 1) && r.work.preparations == 1);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
        /* Helpers are globals the bodies share; a body is its own chunk. */
        CHECK(create(&f,
                     "\\lua{function shout(s) return s .. '!' end}\n"
                     "\\command(note, inputs: (text: string)){ return doc.text(shout(text)) }\n"
                     "\\note(text: \"Hi\")",
                     0));
        CHECK(document_success(&f, &r));
        const char *shouted[] = {"Hi!"};
        CHECK(document_text(r.result, shouted, 1));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    {
        /* Value: commands run no Lua: nothing prepares, and one in text is a problem there. */
        fixture f;
        CHECK(create(&f, "\\command(gutter, inputs: (n: 1), subject: n, value: n * 4.5mm)\nText.",
                     0));
        litryn_document_report r;
        CHECK(document_success(&f, &r) && r.work.preparations == 0);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
        for (unsigned lua = 0; lua < 2; ++lua)
        {
            CHECK(create(&f,
                         lua ? "\\lua{}\n\\command(gutter, inputs: (n: 1), subject: n, value: n * "
                               "4.5mm)\nText \\gutter(2)."
                             : "\\command(gutter, inputs: (n: 1), subject: n, value: n * "
                               "4.5mm)\nText \\gutter(2).",
                         0));
            const litryn_document_request q = document_request(&f);
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            const size_t length = litryn_source_length(f.source);
            CHECK(call_in_error(&r, length - strlen("\\gutter(2)."), 3301,
                                "This is a value: command") &&
                  r.work.preparations == lua && r.work.callbacks == 0);
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            destroy(&f);
        }
    }
    {
        /* The graph admits a declaration at the root without a story. */
        fixture f;
        CHECK(create(&f, "\\command(note, takes: inline){ return body }\n", 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        CHECK(graph.outcome == LITRYN_PUBLISHING_READY && view.story_count == 0);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS declared commands: signature as data, inputs as locals, expression or statement "
         "bodies, string results as text, declaration refusals before any Lua");
    return true;
}

/* The vocabulary authored Content has, built by a callback: same forms, same flow. */
/* A value refused where its call in text stands makes that call, `\\gen{typed}`, stand as its
 * bytes, listed with that problem (LANGUAGE "Problems and their stand-ins"); one nothing in text
 * holds refuses. */
static bool generated_stands_in(const litryn_document_report *report, const char *source)
{
    if (report->outcome != LITRYN_DOCUMENT_EVALUATED ||
        litryn_document_unknown_count(report->result) != 1)
    {
        return false;
    }
    const litryn_semantic_issue issue = litryn_document_unknown(report->result, 0);
    return issue.kind == LITRYN_SEMANTIC_CALL_IN_ERROR &&
           !memcmp(source + issue.origin.start, "\\gen{typed}", 11) &&
           litryn_document_problem_count(report->result) == 1;
}

static bool generated_vocabulary(void)
{
    static const char declared[] =
        "\\style(loose,space-after:7pt)\n"
        "\\paginate(s){%s}\n"
        "\\command(gen, takes: inline, returns: blocks){ return %s }\n"
        "\\command(plain, returns: blocks){ return c.list{body={c.item{body=t('Tail')}}} }\n"
        "\\lua{c=doc\n"
        "function t(s) return doc.text(s) end\n"
        "\n"
        "}\n";

    const struct
    {
        const char *lua;
        const char *first, *last;
        size_t count;
    } accepted[] = {
        {"c.list{kind = 'numbered',start=3,body={c.item{body=t('A')},c.item{body=t('B')}}}", "3.",
         "B", 4},
        {"c.list{body={c.item{body=c.list{body={c.item{body=t('deep')}}}}}}", "\xE2\x80\xA2",
         "deep", 3},
        {"c.link{target='https://example.org',body=t('out')}", "out", "out", 1},
        {"c.link{target='x',body=doc.forward(body)}", "typed", "typed", 1},
        {"c.ref{target='x'}", "?", "?", 1},
        {"c.block{style='loose',composer='line',align='end',body=t('B')}", "B", "B", 1},
        {"c.block{hyphenate=true,word_spacing={min=doc.percent(90),max=doc.percent(120)},"
         "letter_spacing={min=doc.percent(-1),max=doc.percent(2)},"
         "glyph_scaling={desired=doc.percent(100),max=doc.percent(100.5)},body=t('C')}",
         "C", "C", 1},
        /* Desired values other than the defaults, between min and max. */
        {"c.block{word_spacing={desired=doc.percent(110)},"
         "letter_spacing={desired=doc.percent(0.5),max=doc.percent(1)},body=t('D')}",
         "D", "D", 1},
        {"c.heading{level=2,id='x',numbering = 'arabic',body=doc.forward(body)}", "1 typed",
         "1 typed", 1},
        /* A list is a body (LANGUAGE §9), and the short forms are their source forms'. */
        {"c.strong{t('S'), 'T'}", "ST", "ST", 1},
        {"c.nobreak{t('N'), 'B'}", "NB", "NB", 1},
        /* Every text property source's \\format takes, spelled as source spells it. */
        {"c.format{caps='small',digits='oldstyle',digit_spacing='tabular',kerning='none',"
         "ligatures=false,discretionary_ligatures=true,fractions=true,ordinals=false,swash=true,"
         "stylistic_sets={1,20},tracking=0.05*em,strike=true,body=t('O')}",
         "O", "O", 1},
        {"c.format{stylistic_sets={},tracking=-0.1*em,body=t('Q')}", "Q", "Q", 1},
        {"c.format{overprint='none',body=t('P')}", "P", "P", 1},
        /* The other OpenType tags, as source lists them; `{}` none. */
        {"c.format{features={'zero','-calt'},body=t('F')}", "F", "F", 1},
        {"c.format{features={},body=t('F')}", "F", "F", 1},
        /* The character transforms, exact quantities in source's ranges. */
        {"c.format{baseline_shift=2*pt,horizontal_scale=doc.percent(80),"
         "vertical_scale=doc.percent(150),body=t('T')}",
         "T", "T", 1},
        {"c.format{baseline_shift=-0.25*em,horizontal_scale=doc.percent(1000),body=t('U')}", "U",
         "U", 1},
        /* A weight from 1 to 1000 and a width in thousandths, as source's. */
        {"c.format{font_weight=530,font_width=doc.percent(87.5),body=t('W')}", "W", "W", 1},
        {"c.format{text_stroke='black',body=t('S')}", "S", "S", 1},
        {"c.format{text_stroke='none',body=t('S')}", "S", "S", 1},
        {"c.format{text_stroke={r=1,g=2,b=3},body=t('S')}", "S", "S", 1},
        {"c.format{text_stroke={paint={r=1,g=2,b=3},width=0.5*pt,join='bevel'},body=t('S')}", "S",
         "S", 1},
        {"c.format{overprint='stroke',body=t('P')}", "P", "P", 1},
        {"c.color{color='black',body=t('K')}", "K", "K", 1},
        {"c.verb{body='V  W'}", "V  W", "V  W", 1},
        {"c.nobreak{body=doc.forward(body)}", "typed", "typed", 1},
        {"c.underline{body=t('U')}", "U", "U", 1},
        {"c.color{color={r=1,g=2,b=3},body=t('C')}", "C", "C", 1},
        /* The same colour by its digits. */
        {"c.color{color='#010203',body=t('C')}", "C", "C", 1},
        {"c.format{text_stroke='#0A0AC8',body=t('S')}", "S", "S", 1},
        {"c.format{text_stroke={paint='#0a0ac8',width=0.5*pt},body=t('S')}", "S", "S", 1},
        {"c.format{text_stroke={width=0.05*em},body=t('S')}", "S", "S", 1},
    };

    for (size_t i = 0; i < sizeof(accepted) / sizeof(accepted[0]); ++i)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), declared, "\\gen{typed}", accepted[i].lua) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK);
        if (!graph.result)
            fprintf(stderr, "generated %zu: graph outcome %d\n", i, (int)graph.outcome);
        CHECK(graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_semantics *held = NULL;
        CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
                  LITRYN_OK &&
              held);
        request.document.semantics = litryn_document_semantics_index(held);
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (!report.result)
            fprintf(stderr,
                    "generated %zu: document %d realization %d typography %d runtime %d %.*s\n", i,
                    report.outcome, report.realization.outcome,
                    report.realization.typography_outcome, report.runtime.outcome,
                    (int)report.runtime.diagnostic_length, report.diagnostic);
        CHECK(report.result);
        litryn_text_itemization_view v;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &v) == LITRYN_OK);
        const litryn_text_paragraph first_at = litryn_text_paragraph_get(&v, 0);
        const litryn_text_paragraph *first = &first_at;
        const litryn_text_paragraph last_at = litryn_text_paragraph_get(&v, v.paragraph_count - 1);
        const litryn_text_paragraph *last = &last_at;
        const bool same =
            v.paragraph_count == accepted[i].count &&
            first->logical_length == strlen(accepted[i].first) &&
            text_reads(&v, first->logical_start, accepted[i].first, first->logical_length) &&
            last->logical_length == strlen(accepted[i].last) &&
            text_reads(&v, last->logical_start, accepted[i].last, last->logical_length);
        char shown[256];
        if (!same)
            fprintf(stderr, "generated %zu: %zu paragraphs, %s\n", i, v.paragraph_count,
                    text_copy(&v, shown, sizeof(shown)));
        CHECK(same);
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_document_semantics_release(held);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }

    /* Native forms and types only: no String where a Symbol's rules fail, no field source lacks. */
    static const char *const refused[] = {
        "c.heading{level=7,body=t('x')}",
        "c.heading{level=1,id='a b',body=t('x')}",
        "c.heading{level=1,numbering='{q}',body=t('x')}",
        "c.heading{level=1,numbered=true,body=t('x')}",
        "c.heading{level=1,color='red',body=t('x')}",
        "c.list{body={t('not an item')}}",
        "c.list{body={},start=(1/2)}",
        /* A list's items are its body; `items` is no field. */
        "c.list{items={}}",
        "c.item{}",
        "c.list{kind='numbered',numbering='{7}.{n}',body={}}",
        "c.list{numbering='bogus',body={}}",
        /* A literal's text is a string: no Content inside it, one text only. */
        "c.verb(t('x'))",
        "c.verb{'a', 'b'}",
        "c.verb{body='a', style='b'}",
        "c.verbatim()",
        "c.row{body={c.verbatim('x')}}",
        /* A space's kind is one of source's names; a newline takes nothing. */
        "c.space('wide')",
        "c.space(1)",
        "c.space('thin', 'em')",
        "c.newline('x')",
        /* Maths is a string of notation source's parser takes: `&` in an equation only. */
        "c.math(t('x'))",
        "c.math('\\\\frac{a}')",
        "c.math('a & b')",
        "c.math('\\\\nosuchname')",
        "c.equation{}",
        "c.equation{'a', body='b'}",
        "c.equation{'a', level=1}",
        "c.equation{'a', start=0}",
        "c.equation{'a', id='a b'}",
        "c.row{body={c.equation('a')}}",
        "c.nobreak{}",
        "c.nobreak{body=t('x'),style='a'}",
        "c.strong{t('a'),body=t('b')}",
        "c.underline{body=t('x'),italic=true}",
        "c.color{body=t('x')}",
        "c.color{color=1,body=t('x')}",
        /* An OpenType word, set number or tracking that source's property does not take. */
        "c.format{caps='large',body=t('x')}",
        "c.format{kerning=true,body=t('x')}",
        "c.format{ligatures='on',body=t('x')}",
        "c.format{stylistic_sets={21},body=t('x')}",
        "c.format{stylistic_sets={x=1},body=t('x')}",
        "c.format{features={'liga'},body=t('x')}",
        "c.format{features={'zero','zero'},body=t('x')}",
        "c.format{features={'zer'},body=t('x')}",
        "c.format{features='zero',body=t('x')}",
        "c.format{features={z='zero'},body=t('x')}",
        "c.format{features={1},body=t('x')}",
        "c.format{tracking=1.5*em,body=t('x')}",
        "c.format{tracking=1*pt,body=t('x')}",
        "c.format{baseline_shift=1001*pt,body=t('x')}",
        "c.format{baseline_shift=doc.percent(5),body=t('x')}",
        "c.format{horizontal_scale=doc.percent(0),body=t('x')}",
        "c.format{vertical_scale=1*pt,body=t('x')}",
        "c.format{slant=12,body=t('x')}",
        "c.format{font_weight=0,body=t('x')}",
        "c.format{font_weight=450.5,body=t('x')}",
        "c.format{font_weight=1001,body=t('x')}",
        "c.format{italic='flip',body=t('x')}",
        "c.format{italic=1,body=t('x')}",
        "c.format{font_width=doc.percent(87.55),body=t('x')}",
        "c.format{font_width=1*pt,body=t('x')}",
        "c.format{strike={paint='black'},body=t('x')}",
        "c.format{features={'smcp'},body=t('x')}",
        /* Overprint is one of source's words. A text stroke is a name, a colour or a line of
         * paint, width and join, as source's: no Boolean, number, other part, empty record, width
         * that is not positive, or join source lacks. */
        "c.format{overprint=true,body=t('x')}",
        "c.format{overprint='over',body=t('x')}",
        "c.format{text_stroke=true,body=t('x')}",
        "c.format{text_stroke=2,body=t('x')}",
        "c.format{text_stroke={},body=t('x')}",
        "c.format{text_stroke={dash={1*pt}},body=t('x')}",
        "c.format{text_stroke={cap='round'},body=t('x')}",
        "c.format{text_stroke={width=0*pt},body=t('x')}",
        "c.format{text_stroke={width=-1*em},body=t('x')}",
        "c.format{text_stroke={width=-1*pt},body=t('x')}",
        "c.format{text_stroke={join='square'},body=t('x')}",
        "c.format{text_stroke={paint=true},body=t('x')}",
        "c.format{text_stroke={r=1,g=2},body=t('x')}",
        "c.format{text_stroke={r=1,g=2,b=300},body=t('x')}",
        "c.link{body=t('x')}",
        "c.link{target='a b',body=t('x')}",
        "c.list{kind='lettered',body={}}",
        "c.ref{}",
        "c.ref{target='x',show='page'}",
        /* A figure allows at most one picture and at most one caption. */
        "c.figure{c.caption{body=t('x')},c.caption{body=t('y')}}",
        "c.figure{c.image{file='pic.png'},c.place{'a'}}",
        "c.figure{c.image{file='pic.png'},t('x')}",
        "c.figure{start=0,body=c.image{file='pic.png'}}",
        "c.figure{width=(1*inch),body=c.image{file='pic.png'}}",
        "c.caption{}",
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), declared, "\\gen{typed}", refused[i]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        CHECK(call_in_error(&report, (size_t)(strstr(source, "\\gen{typed}") - source), 3199,
                            "was given something it does not take"));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    /* A composition value the source record refuses, it refuses here too, at realization. */
    static const char *const invalid[] = {
        "c.block{align='sideways',body=t('x')}",
        "c.block{composer='fast',body=t('x')}",
        "c.block{no_such_field='on',body=t('x')}",
        "c.block{word_spacing={max=doc.percent(201)},body=t('x')}",
        "c.block{letter_spacing={desired=doc.percent(1)},body=t('x')}",
        "c.block{word_spacing={desired=doc.percent(140)},body=t('x')}",
        "c.block{glyph_scaling={min=doc.percent(98),desired=doc.percent(99)},body=t('x')}",
        "c.block{word_spacing={stretch=doc.percent(20)},body=t('x')}",
        "c.block{font_expansion='on',body=t('x')}",
        "c.block{tracking='on',body=t('x')}",
        "c.block{style='no-style',body=t('x')}",
        "c.figure{c.image{file='absent.png'}}",
        /* A colour's name the document does not declare, or a name that is no colour. */
        "c.color{color='no-such-colour',body=t('x')}",
        "c.color{color='loose',body=t('x')}",
        /* An equation, a block, stands in no heading (inline maths may, LANGUAGE §12). */
        "c.heading{body=c.content{t('x '),c.equation('a')}}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), declared, "\\gen{typed}", invalid[i]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        /* An unknown key is no option of doc.block at all: it refuses as the call runs. */
        const bool stands_in = generated_stands_in(&report, source);
        if (!stands_in && report.outcome != LITRYN_DOCUMENT_REALIZATION)
            fprintf(stderr, "invalid %zu: document %d\n", i, report.outcome);
        CHECK(stands_in || (!report.result && (report.outcome == LITRYN_DOCUMENT_REALIZATION ||
                                               i == 2 || i == 8 || i == 9)));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS generated lists, items, links, references and blocks use the native forms and "
         "refuse what source refuses, or stand in where their call does");
    return true;
}

/* A numbering format of any length (LANGUAGE §12 "Limits", DEVELOPMENT "No artificial limits"),
 * 47, 48, 49 and 300 bytes: a generated heading's own format and a `for:` style's number their
 * headings whole in the evaluated index, which holds the style's id and format again and outlives
 * the graph; a page's format of a prefix of each length labels its page whole, which a call reads
 * as `doc.page_number()`, through every allocation failure of the evaluation at 300. */
static bool long_numbering_formats(void)
{
    static const size_t lengths[] = {44, 45, 46, 297};
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        const size_t n = lengths[k];
        char *prefix = malloc(n + 1);
        CHECK(prefix);
        for (size_t i = 0; i < n; ++i)
        {
            prefix[i] = (char)('a' + i % 26);
        }
        prefix[n] = 0;
        const size_t capacity = 4 * n + 1024;
        char *source = malloc(capacity);
        char *expected = malloc(n + 16);
        CHECK(source && expected);
        const int written = snprintf(
            source, capacity,
            "\\style(for: \\heading(level: 2), numbering: \"%s{n}\")\n"
            "\\command(sec, returns: blocks){ return doc.heading({level=1,id='made',"
            "numbering='%s{n}',body=doc.text('Made')}) }\n"
            "\\command(folio){ return doc.content({doc.page_number()}) }\n"
            "\\page(p,width:8in,height:10in,bleed:0in,numbering:\"%s{n}\",decorations:[base])\n"
            "\\artwork(base){\\frame(footer,x:1in,y:8in,width:2in,height:1in){Page \\folio}}\n"
            "\\paginate(a){\\sec\n\n\\heading(two,level:2){Two}}\n",
            prefix, prefix, prefix);
        CHECK(written > 0 && (size_t)written < capacity);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_semantics *held = NULL;
        CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
                  LITRYN_OK &&
              held);
        const litryn_semantic_index *authored = litryn_publishing_semantics(graph.result);
        const litryn_semantic_index *x = litryn_document_semantics_index(held);
        const litryn_semantic_style *styles = x->styles.data;
        const litryn_semantic_style *from = authored->styles.data;
        CHECK(x->styles.length == authored->styles.length && x->styles.length);
        for (size_t i = 0; i < x->styles.length; ++i)
        {
            CHECK(styles[i].id != from[i].id &&
                  styles[i].numbering.length == from[i].numbering.length);
            CHECK(!styles[i].numbering.length ||
                  styles[i].numbering.format != from[i].numbering.format);
        }
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        /* The page's label, read by the call in its decoration's text. */
        size_t story = 0;
        while (story < view.story_count &&
               !litryn_publishing_story_at(graph.result, story).copy.text)
        {
            ++story;
        }
        CHECK(story < view.story_count);
        request.document.story = story;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
              report.result);
        snprintf(expected, n + 16, "Page %s1", prefix);
        const char *page[] = {expected};
        CHECK(document_text(report.result, page, 1));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        if (n == 297)
        {
            test_allocator_state memory = {0};
            CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                      LITRYN_OK &&
                  report.result);
            const size_t attempts = memory.attempts;
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            CHECK(!memory.live_count && !memory.metadata_error);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory = (test_allocator_state){.fail_on_attempt = fail};
                report = (litryn_document_report){0};
                CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                          LITRYN_ERROR_OUT_OF_MEMORY &&
                      !report.result && !memory.live_count && !memory.metadata_error);
            }
        }
        /* The generated heading by its own format, the written one by the style's, read after
         * the graph is gone. */
        litryn_publishing_report_destroy(&graph);
        const litryn_semantic_entry *made = litryn_semantic_find_label(x, "made");
        const litryn_semantic_entry *two = litryn_semantic_find_label(x, "two");
        snprintf(expected, n + 16, "%s1", prefix);
        CHECK(made && made->generated && !strcmp(label_of(x, made), expected) &&
              made->numbering.length == n + 3 && !memcmp(made->numbering.format, prefix, n));
        CHECK(two && !strcmp(label_of(x, two), expected));
        for (size_t i = 0; i < x->styles.length; ++i)
        {
            CHECK(!styles[i].numbering.length || (styles[i].numbering.length == n + 3 &&
                                                  !memcmp(styles[i].numbering.format, prefix, n) &&
                                                  !strcmp(styles[i].numbering.format + n, "{n}")));
        }
        litryn_document_semantics_release(held);
        destroy(&f);
        free(expected);
        free(source);
        free(prefix);
    }
    puts("PASS numbering formats of 47, 48, 49 and 300 bytes number generated and styled headings "
         "and label a page whole, held by the evaluated index after the graph");
    return true;
}

static litryn_result no_page_headings(const litryn_page_answers *answers, void *user,
                                      litryn_vector *out)
{
    (void)answers;
    (void)user;
    (void)out;
    return LITRYN_OK;
}

/* A text pages repeat meets a limit of one call (SCRIPTING "Limits of one call") once for all of
 * them, each still set with what it asks of its own page: no call that met one is run for another
 * page, nor one of its command after it, wherever on the page that is. */
static bool repeated_calls_stop_once(void)
{
    static const char source[] =
        "\\command(turns, inputs: (n: 0)){ while n > 1 do end return 'turn ' .. n }\n"
        "\\page(p, width: 4in, height: 4in, decorations: [base])\n"
        "\\page(q, width: 4in, height: 4in, decorations: [base])\n"
        "\\artwork(base){\\frame(foot, x: 1in, y: 3in, width: 2in, height: 0.5in){"
        "\\turns(n: 1), \\turns(n: 2), \\turns(n: 1) and \\turns(n: 3) on \\page-number}}\n"
        "\\paginate(a){\\turns(n: 1)}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_page_answers answers;
    CHECK(litryn_page_answers_init(&answers, litryn_allocator_system(), graph.result,
                                   litryn_publishing_semantics(graph.result), no_page_headings,
                                   NULL) == LITRYN_OK);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.answers = &answers;
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    size_t shown = 0;
    for (size_t story = 0; story < view.story_count; ++story)
    {
        if (!litryn_publishing_story_at(graph.result, story).copy.text)
        {
            continue;
        }
        request.document.story = story;
        litryn_document_report report;
        CHECK(document_requested(&request, &report));
        static const char *const pages[] = {
            "turn 1, \\turns(n: 2), \\turns(n: 1) and \\turns(n: 3) on 1",
            "turn 1, \\turns(n: 2), \\turns(n: 1) and \\turns(n: 3) on 2"};
        CHECK(shown < 2 && document_text(report.result, &pages[shown], 1));
        /* The first call on each page, and the one that never ends on the first. */
        CHECK(report.work.replays == (shown ? 1 : 2));
        CHECK(litryn_document_problem_count(report.result) == 3 &&
              litryn_document_unknown_count(report.result) == 1);
        const litryn_semantic_issue told = litryn_document_unknown(report.result, 0);
        CHECK(litryn_semantic_issue_code(&told) == 3435 &&
              told.origin.start == (size_t)(strstr(source, "\\turns(n: 2)") - source) &&
              strstr(told.label, "more steps than a call may"));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        ++shown;
    }
    CHECK(shown == 2);
    litryn_page_answers_destroy(&answers);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a call of a repeated text that met a limit is run for no other page");
    return true;
}

/* What evaluation has no say in, a story without calls among it, the evaluated index shares with
 * the graph's: it outlives that graph, its references' targets' ids among what it holds. */
static bool evaluated_references_outlive_graph(void)
{
    static const char source[] =
        "\\command(sec, returns: blocks){ return doc.heading({level=1,id='made',"
        "body=doc.text('Made')}) }\n"
        "\\paginate(a){\\sec}\n"
        "\\paginate(b){\\heading(far-target,level:1){Far}\n\n\\ref(far-target) and \\ref(made)}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    litryn_document_semantics *held = NULL;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
              LITRYN_OK &&
          held);
    const litryn_semantic_index *x = litryn_document_semantics_index(held);
    litryn_publishing_report_destroy(&graph);
    static const char *const targets[] = {"far-target", "made"};
    litryn_semantic_records_cursor at = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_semantic_reference *r = litryn_semantic_next_reference(x, &at);
        CHECK(r && !strcmp(r->label, targets[i]));
    }
    CHECK(!litryn_semantic_next_reference(x, &at));
    const litryn_semantic_entry *far = litryn_semantic_find_label(x, "far-target");
    CHECK(far && !strcmp(far->title, "Far") && litryn_semantic_find_label(x, "made"));
    litryn_document_semantics_release(held);
    destroy(&f);
    puts("PASS the evaluated index holds what it shares with the graph's after the graph");
    return true;
}

/* The items of a list a call makes are the evaluated index's as a written list's are: counted from
 * its `start:`, numbered by its `numbering:`, each in the item it stands in, written or made; a
 * bullet counts none. Those
 * in the body of a note follow the text's and stand in no item of it, the note written or made. */
static bool generated_items(void)
{
    static const char before[] =
        "\\command(steps, returns: blocks){\n"
        "  return c.list{kind='numbered', numbering='{p}{1}.{n:a}', start=2, body={\n"
        "      c.item{body=c.content{'x', c.list{body={c.item{body='y'}}}}}, c.item{body='z'}}}\n"
        "}\n"
        "\\command(noted){\n"
        "  return c.footnote{body=c.list{kind='numbered', numbering='{p}{n:i}', body={\n"
        "      c.item{body='u'}, c.item{body='v'}}}}\n"
        "}\n"
        "\\lua{c=doc}\n"
        "\\paginate(a){\\heading(numbering: arabic){H}\n\n"
        "\\list(kind: numbered){\\item{One ";
    static const char *const note[] = {
        "\\noted",
        "\\footnote{\\list(kind: numbered, numbering: \"{p}{n:i}\"){\\item{u}\\item{v}}}",
    };
    static const char after[] = ".\n\n\\steps}\\item{Two}}\n\n\\steps}\n";

    static const struct
    {
        const char *number;
        size_t parent; /* The entry the item stands in; SIZE_MAX for none. */
        unsigned level;
        bool numbered, generated;
    } expected[] = {
        {"1.", SIZE_MAX, 1, true, false},    {"1.1.b", 0, 2, true, true},
        {"\xE2\x80\xA2", 1, 3, false, true}, {"1.1.c", 0, 2, true, true},
        {"2.", SIZE_MAX, 1, true, false},    {"1.b", SIZE_MAX, 1, true, true},
        {"\xE2\x80\x93", 5, 2, false, true}, {"1.c", SIZE_MAX, 1, true, true},
        {"i", SIZE_MAX, 1, true, true},      {"ii", SIZE_MAX, 1, true, true},
    };

    enum
    {
        ITEMS = sizeof(expected) / sizeof(expected[0]),
        NOTE_ITEMS = 2
    };

    for (size_t written = 0; written < 2; ++written)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%s%s%s", before, note[written], after) <
              (int)sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_semantics *held = NULL;
        CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
                  LITRYN_OK &&
              held);
        const litryn_semantic_index *x = litryn_document_semantics_index(held);
        CHECK(!litryn_semantic_issue_count(x));
        const litryn_semantic_entry *items[ITEMS] = {NULL};
        size_t count = 0;
        for (size_t i = 0; i < litryn_semantic_count(x); ++i)
        {
            const litryn_semantic_entry *e = litryn_semantic_at(x, i);
            if (e->kind == LITRYN_SEMANTIC_ITEM)
            {
                CHECK(count < ITEMS);
                items[count++] = e;
            }
        }
        CHECK(count == ITEMS);
        for (size_t i = 0; i < ITEMS; ++i)
        {
            const litryn_semantic_entry *e = items[i];
            const litryn_semantic_entry *in = litryn_semantic_owner(x, e);
            const bool made = expected[i].generated && (!written || i < ITEMS - NOTE_ITEMS);
            if (strcmp(label_of(x, e), expected[i].number) || e->level != expected[i].level ||
                e->numbered != expected[i].numbered || e->generated != made ||
                in != (expected[i].parent == SIZE_MAX ? NULL : items[expected[i].parent]))
            {
                fprintf(stderr, "item %zu: \"%s\" level %u numbered %d generated %d\n", i,
                        label_of(x, e), e->level, e->numbered, e->generated);
                return false;
            }
            CHECK(!e->generated || litryn_semantic_find_generated(x, e->made) == e);
        }
        litryn_document_semantics_release(held);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS the items of generated lists are numbered in the evaluated index, as written ones");
    return true;
}

/* The evaluated index: logical order and numbers across stories and repeated calls, exact issues,
 * laziness, and failure cleanup. */
static bool generated_semantics(void)
{
    static const char source[] =
        "\\document(reading-order:[a,b])\n"
        "\\command(sec, inputs: (name: symbol, show: true), takes: inline, returns: blocks){\n"
        "  if not show then return doc.text('hidden') end\n"
        "  return doc.content({c.heading({level=1,numbering = 'arabic',id=name,\n"
        "                                 body=doc.content({doc.text('T '),doc.forward(body)})}),\n"
        "                      c.ref({target=name})})\n"
        "}\n"
        "\\command(bare, returns: blocks){ return c.heading({level=2,body=doc.text('Plain')}) }\n"
        "\\lua{c=doc\n"
        "\n"
        "}\n"
        "\\paginate(b){\\sec(name:two){B}\n"
        "\n"
        "\\heading(own,level:1,numbering: arabic){Own}\n"
        "\n"
        "\\sec(name:three,show:false){\\heading(gone,level:1){Gone}}}\n"
        "\\paginate(a){\\sec(name:one){A}\n"
        "\n"
        "\\bare}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    const litryn_semantic_index *authored = litryn_publishing_semantics(graph.result);
    CHECK(authored->calls && litryn_semantic_count(authored) == 2 &&
          !litryn_semantic_issue_count(authored));
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    litryn_document_semantics *held = NULL;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
              LITRYN_OK &&
          held);
    const litryn_semantic_index *x = litryn_document_semantics_index(held);
    /* Reading order a, b; the omitted input's heading is absent; Plain takes no number. */
    CHECK(litryn_semantic_count(x) == 4 && !litryn_semantic_issue_count(x));
    const litryn_semantic_entry *e[4];
    for (size_t i = 0; i < 4; ++i)
    {
        e[i] = litryn_semantic_at(x, i);
        CHECK(litryn_semantic_place(x, e[i]) == i);
    }
    CHECK(e[0]->generated && !strcmp(e[0]->label, "one") && !strcmp(label_of(x, e[0]), "1") &&
          !strcmp(e[0]->title, "T A"));
    CHECK(e[1]->generated && !e[1]->label[0] && !litryn_semantic_labelled(x, e[1]) &&
          !strcmp(e[1]->title, "Plain"));
    CHECK(e[2]->generated && !strcmp(e[2]->label, "two") && !strcmp(label_of(x, e[2]), "2"));
    CHECK(!e[3]->generated && !strcmp(e[3]->label, "own") && !strcmp(label_of(x, e[3]), "3"));
    CHECK(litryn_semantic_find_generated(x, e[2]->made) == e[2]);
    CHECK(!litryn_semantic_find_label(x, "gone"));
    CHECK(litryn_document_semantics_calls(held) == 4);
    /* The source alone is unchanged, and a second collection is the same. */
    litryn_document_semantics *again = NULL;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &again) ==
              LITRYN_OK &&
          again);
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_semantic_index *other = litryn_document_semantics_index(again);
        const litryn_semantic_entry *y = litryn_semantic_at(other, i);
        CHECK(y && !strcmp(label_of(x, e[i]), label_of(other, y)) &&
              !strcmp(e[i]->label, y->label) && litryn_semantic_same_made(e[i]->made, y->made));
    }
    litryn_document_semantics_release(again);

    /* Realization numbers the generated heading and resolves across stories. */
    request.document.semantics = x;
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    CHECK(!strcmp(view.stories[0].id, "b"));
    request.document.story = 0;
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.result);
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &items) == LITRYN_OK);
    CHECK(items.paragraph_count >= 2 && litryn_text_paragraph_get(&items, 0).logical_length == 5 &&
          text_reads(&items, litryn_text_paragraph_get(&items, 0).logical_start, "2 T B", 5));
    CHECK(litryn_text_paragraph_of(&items, 0)->heading_level == 1);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    request.document.semantics = NULL;
    litryn_document_semantics_release(held);

    /* Allocation failure at any point leaves nothing, and never a partial index. */
    size_t attempts = 0;
    {
        test_allocator_state memory = {0};
        CHECK(litryn_document_semantics_collect(test_allocator_make(&memory), &request, NULL,
                                                &held) == LITRYN_OK &&
              held);
        attempts = memory.attempts;
        litryn_document_semantics_release(held);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    for (size_t fail = 1; fail <= attempts; fail += 1 + attempts / 200)
    {
        test_allocator_state memory = {.fail_on_attempt = fail};
        held = NULL;
        const litryn_result r =
            litryn_document_semantics_collect(test_allocator_make(&memory), &request, NULL, &held);
        litryn_document_semantics_release(held);
        CHECK(!memory.live_count && !memory.metadata_error);
        CHECK(r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* A document with nothing to generate has no collection and no extra work. */
    CHECK(create(&f, "\\paginate(s){\\heading(level:1,numbering: arabic){H}}\n", 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    request = document_request(&f);
    request.document.publishing = graph.result;
    held = (litryn_document_semantics *)(uintptr_t)1;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
              LITRYN_OK &&
          held == NULL);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* A call in error shows nothing and the rest is collected, and so it is where the helpers do
     * not run. Evaluation of that story reports each. */
    static const char *const failing[] = {
        "\\command(x){ error('stop') }\n"
        "\\paginate(s){\\x\n\n\\heading(level: 1){H}}\n",
        "\\lua{x = = 1}\n\\command(x){ 'a' }\n\\paginate(s){\\x\n\n\\heading(level: 1){H}}\n"};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(create(&f, failing[i], 0));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        request = document_request(&f);
        request.document.publishing = graph.result;
        held = (litryn_document_semantics *)(uintptr_t)1;
        CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
                  LITRYN_OK &&
              held && litryn_semantic_count(litryn_document_semantics_index(held)) == 1);
        litryn_document_semantics_release(held);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS evaluated semantic index: logical order, numbers, laziness, failure cleanup");
    return true;
}

/* \underline{…} and \color(value){…} are \format(underline: true) and \format(color: value). */
static bool short_formats(void)
{
    fixture f;
    CHECK(create(&f, "a\\underline{b}\\color((r: 200, g: 0, b: 0)){c}", 0));
    litryn_document_report r;
    CHECK(document_success(&f, &r));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(r.result)), &view) ==
          LITRYN_OK);
    CHECK(view.utf8_length == 3);
    litryn_u32 decoration[3] = {0}, color[3] = {0};
    for (size_t i = 0; i < view.item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_get(&view, i);
        litryn_typography_context context;
        CHECK(litryn_typography_get_context(view.typography, item.context, &context) == LITRYN_OK);
        for (size_t k = item.logical_start; k < item.logical_start + item.logical_length; ++k)
        {
            decoration[k] = context.values->decoration;
            color[k] = context.values->color;
        }
    }
    CHECK(!(decoration[0] & LITRYN_TYPOGRAPHY_UNDERLINE) &&
          (decoration[1] & LITRYN_TYPOGRAPHY_UNDERLINE) &&
          !(decoration[2] & LITRYN_TYPOGRAPHY_UNDERLINE));
    CHECK(color[0] != color[2] && (color[2] & 0xffffffu) == 0xc80000u);
    litryn_document_destroy(r.result);
    litryn_document_report_release(&r);
    destroy(&f);
    puts("PASS \\underline and \\color are one-property formats");
    return true;
}

/* Text of the first story of `text`, evaluated through its graph; NULL report.result on refusal. */
static bool story_report(fixture *f, const char *text, litryn_publishing_report *graph,
                         litryn_document_report *report)
{
    CHECK(create(f, text, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f->source, source_id,
                                            f->authored, NULL, NULL, graph) == LITRYN_OK &&
          graph->result);
    litryn_document_request request = document_request(f);
    request.document.publishing = graph->result;
    request.document.story = 0;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, report) == LITRYN_OK);
    return true;
}

/* A nested scope's range is merged with the one it inherits field by field, so a part it writes
 * past an inherited desired value is a problem at that part (LANGUAGE §6). */
static bool nested_composition_order(void)
{
    static const char source[] = "\\paginate(s){\\block(word-spacing:(desired:120%)){A\n\n"
                                 "\\heading(level:2,word-spacing:(max:110%)){B}}}\n";
    fixture f;
    litryn_publishing_report graph = {0};
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    /* The heading stands as its bytes (LANGUAGE "Problems and their stand-ins"). */
    CHECK(problem_at(&report, (size_t)(strstr(source, "110%") - source)));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* The context values of logical byte `at` of the story's text. */
static bool values_at(const litryn_document_result *r, size_t at, litryn_typography_values *out)
{
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(r)), &view) ==
          LITRYN_OK);
    bool found = false;
    for (size_t i = 0; i < view.item_count && !found; ++i)
    {
        const litryn_text_item item = litryn_text_item_get(&view, i);
        if (at >= item.logical_start && at < item.logical_start + item.logical_length)
        {
            litryn_typography_context context;
            CHECK(litryn_typography_get_context(view.typography, item.context, &context) ==
                  LITRYN_OK);
            *out = *context.values;
            found = true;
        }
    }
    CHECK(found);
    return true;
}

/* `for:` styles (LANGUAGE §6): an element's own `for:` style beats text inherited from an
 * enclosing \format; the more specific style wins; equal specificity setting one property on one
 * element refuses there; list items take their list's style by kind and nesting level. */
static bool for_styles(void)
{
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f,
                       "\\style(x, color: (r: 255, g: 0, b: 0))\n"
                       "\\style(for: \\link, color: (r: 0, g: 0, b: 255))\n"
                       "\\paginate(s){\\format(x){ab \\link(\"https://e.org\"){cd}}}\n",
                       &graph, &report));
    CHECK(report.result);
    litryn_typography_values v;
    CHECK(values_at(report.result, 0, &v) && (v.color & 0xffffffu) == 0xff0000u);
    CHECK(values_at(report.result, 3, &v) && (v.color & 0xffffffu) == 0x0000ffu);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    CHECK(story_report(&f,
                       "\\style(for: \\list, font-size: 9pt)\n"
                       "\\style(for: \\list(level: 2), font-size: 11pt)\n"
                       "\\style(for: \\list(kind: numbered, level: 2), font-size: 13pt)\n"
                       "\\paginate(s){\\list{\\item{A\n"
                       "\n"
                       "\\list(kind: numbered){\\item{B}}}}}\n",
                       &graph, &report));
    CHECK(report.result);
    /* The text is "•A1.B": the markers are generated text of their items. */
    CHECK(values_at(report.result, 3, &v) && v.font_size.absolute.numerator == 1 &&
          v.font_size.absolute.denominator == 8);
    CHECK(values_at(report.result, 6, &v) && v.font_size.absolute.numerator == 13 &&
          v.font_size.absolute.denominator == 72);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    CHECK(story_report(&f,
                       "\\style(a, for: \\link, color: (r: 255, g: 0, b: 0))\n"
                       "\\style(b, for: \\link, color: (r: 0, g: 0, b: 255), italic: true)\n"
                       "\\paginate(s){See \\link(\"https://e.org\"){here}.}\n",
                       &graph, &report));
    CHECK(not_as_written(LITRYN_OK, &report));
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* A style built on another matching style refines it: one declaration counts once. */
    CHECK(story_report(&f,
                       "\\style(a, for: \\link, color: (r: 255, g: 0, b: 0), italic: true)\n"
                       "\\style(b, for: \\link, base: a, color: (r: 0, g: 0, b: 255))\n"
                       "\\paginate(s){\\link(\"https://e.org\"){here}}\n",
                       &graph, &report));
    CHECK(report.result);
    CHECK(values_at(report.result, 0, &v) && (v.color & 0xffffffu) == 0x0000ffu &&
          v.style == LITRYN_TYPOGRAPHY_ITALIC);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS for: styles: own beats inherited, most specific wins, a refinement wins, equal "
         "ties refuse");
    return true;
}

/* Text lines (LANGUAGE §5, §6): `underline:` takes a paint, a line's name or a record of
 * paint, width and offset, merging by part with the underline it overrides; `true` is the face's
 * line in the text's colour, and any other part refuses. */
static bool text_lines(void)
{
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(
        &f,
        "\\let(fine-rule: (paint: (r: 0, g: 0, b: 255), width: 0.25pt))\n"
        "\\paginate(s){\\format(underline: (paint: (r: 255, g: 0, b: 0), width: "
        "0.5pt)){a\\format(underline: (offset: 2pt)){b}}"
        "\\format(underline: (r: 0, g: 128, b: 0)){c}"
        "\\format(underline: fine-rule){d}\\underline{e}\\format(underline: true){f}}\n",
        &graph, &report));
    CHECK(report.result);
    litryn_typography_values v;
    CHECK(values_at(report.result, 0, &v) && (v.decoration & LITRYN_TYPOGRAPHY_UNDERLINE) &&
          v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0xff0000u) &&
          v.underline.set == LITRYN_TYPOGRAPHY_LINE_WIDTH &&
          v.underline.width.absolute.numerator == 1 &&
          v.underline.width.absolute.denominator == 144);
    /* Merged: the red half-point line, now two points below the baseline. */
    CHECK(values_at(report.result, 1, &v) &&
          v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0xff0000u) &&
          v.underline.set == (LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_OFFSET) &&
          v.underline.offset.absolute.numerator == 1 &&
          v.underline.offset.absolute.denominator == 36);
    CHECK(values_at(report.result, 2, &v) &&
          v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x008000u) && !v.underline.set);
    CHECK(values_at(report.result, 3, &v) &&
          v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.underline.width.absolute.denominator == 288);
    for (size_t at = 4; at < 6; ++at)
    {
        CHECK(values_at(report.result, at, &v) && (v.decoration & LITRYN_TYPOGRAPHY_UNDERLINE) &&
              !v.underline.color && !v.underline.set);
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* The same lines from named styles, a `for:` style and the document style. */
    CHECK(story_report(&f,
                       "\\let(fine-rule: (paint: (r: 0, g: 0, b: 255), width: 0.25pt))\n"
                       "\\style(s, underline: (paint: (r: 200, g: 0, b: 0), offset: 2pt))\n"
                       "\\style(for: \\link, underline: fine-rule)\n"
                       "\\style(doc, underline: (width: 0.5pt))\n"
                       "\\document(style: doc)\n"
                       "\\paginate(s){\\format(s){a}\\link(\"https://e.org\"){b}c}\n",
                       &graph, &report));
    CHECK(report.result);
    CHECK(values_at(report.result, 0, &v) &&
          v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0xc80000u) &&
          (v.underline.set & LITRYN_TYPOGRAPHY_LINE_OFFSET));
    CHECK(values_at(report.result, 1, &v) &&
          v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.underline.width.absolute.denominator == 288);
    CHECK(values_at(report.result, 2, &v) && (v.decoration & LITRYN_TYPOGRAPHY_UNDERLINE) &&
          !v.underline.color && v.underline.set == LITRYN_TYPOGRAPHY_LINE_WIDTH &&
          v.underline.width.absolute.denominator == 144);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* A strike and an overline are lines too, dashed as an underline may be; `\\strike` is
     * `strike: true`, the face's line; `dash: []` is solid again. */
    CHECK(story_report(
        &f,
        "\\let(fine-rule: (paint: (r: 0, g: 0, b: 255), width: 0.5pt))\n"
        "\\paginate(s){\\format(strike: (width: 1pt, offset: -3pt, dash: [3pt, "
        "1pt])){a} \\format(overline: fine-rule){b} \\format(strike: fine-rule){\\strike{c}} "
        "\\format(underline: (dash: [1pt, 2pt, 3pt])){\\format(underline: (dash: "
        "[])){d}}}\n",
        &graph, &report));
    CHECK(report.result);
    CHECK(values_at(report.result, 0, &v) && (v.decoration & LITRYN_TYPOGRAPHY_STRIKE) &&
          v.strike.set == (LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_OFFSET |
                           LITRYN_TYPOGRAPHY_LINE_DASH) &&
          v.strike.offset.absolute.negative && v.strike.dash_count == 2 &&
          !(v.decoration & LITRYN_TYPOGRAPHY_UNDERLINE));
    CHECK(values_at(report.result, 2, &v) && (v.decoration & LITRYN_TYPOGRAPHY_OVERLINE) &&
          v.overline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.overline.set == LITRYN_TYPOGRAPHY_LINE_WIDTH);
    CHECK(values_at(report.result, 4, &v) && (v.decoration & LITRYN_TYPOGRAPHY_STRIKE) &&
          !v.strike.color && !v.strike.set);
    CHECK(values_at(report.result, 6, &v) && (v.decoration & LITRYN_TYPOGRAPHY_UNDERLINE) &&
          !v.underline.dash_count && !(v.underline.set & LITRYN_TYPOGRAPHY_LINE_DASH));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* A text line's paint may be a gradient (LANGUAGE §5), in place, by name or as a named
     * line's, kept once in typography's table of gradients with its first stop as its colour. */
    CHECK(story_report(&f,
                       "\\let(tide: \\linear-gradient([(r: 10, g: 0, b: 0), white]), "
                       "glow: (paint: tide, width: 1pt))\n"
                       "\\paginate(s){\\format(underline: tide){a}"
                       "\\format(strike: (paint: \\linear-gradient([(r: 10, g: 0, b: 0), white]), "
                       "width: 2pt)){b}\\format(overline: glow){c}\\format(underline: (r: 180, g: "
                       "80, b: 40)){d}}\n",
                       &graph, &report));
    CHECK(report.result);
    {
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK);
        CHECK(values_at(report.result, 0, &v) && v.underline.gradient &&
              v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0a0000u));
        const litryn_gradient *g =
            litryn_typography_gradient_at(view.typography, v.underline.gradient);
        const litryn_gradient_stop *stops = NULL;
        size_t count = 0;
        CHECK(g && g->count == 2 &&
              litryn_stop_table_gradient(litryn_typography_stop_lists(view.typography), g->stops,
                                         &stops, &count) &&
              count == 2 && stops[1].rgb == 0xffffffu &&
              litryn_typography_gradient_count(view.typography) == 1);
        const litryn_u32 tide = v.underline.gradient;
        CHECK(values_at(report.result, 1, &v) && v.strike.gradient == tide &&
              v.strike.set == LITRYN_TYPOGRAPHY_LINE_WIDTH);
        CHECK(values_at(report.result, 2, &v) && v.overline.gradient == tide &&
              v.overline.width.absolute.denominator == 72);
        CHECK(values_at(report.result, 3, &v) && !v.underline.gradient &&
              v.underline.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0xb45028u));
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* Gradients that paragraphs write each for itself lie in that table together, in order. */
    CHECK(story_report(&f,
                       "\\paginate(s){\\color(\\linear-gradient([(r: 1, g: 0, b: 0), white])){a}"
                       "\n\nb\n\n\\color(\\linear-gradient([(r: 2, g: 0, b: 0), white])){c}\n\n"
                       "\\format(underline: \\linear-gradient([(r: 3, g: 0, b: 0), white])){d}\n\n"
                       "\\color(\\linear-gradient([(r: 1, g: 0, b: 0), white])){e}}\n",
                       &graph, &report));
    CHECK(report.result);
    {
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK);
        const litryn_stop_table *lists = litryn_typography_stop_lists(view.typography);
        const litryn_gradient *all = litryn_typography_gradient_at(view.typography, 1);
        CHECK(all && litryn_typography_gradient_count(view.typography) == 3 &&
              !litryn_typography_gradient_at(view.typography, 0) &&
              !litryn_typography_gradient_at(view.typography, 4));
        for (litryn_u32 k = 0; k < 3; ++k)
        {
            const litryn_gradient_stop *stops = NULL;
            size_t count = 0;
            CHECK(litryn_typography_gradient_at(view.typography, k + 1) == all + k &&
                  litryn_stop_table_gradient(lists, all[k].stops, &stops, &count) && count == 2 &&
                  stops[0].rgb == (k + 1) << 16 && stops[1].rgb == 0xffffffu);
        }
        CHECK(values_at(report.result, 0, &v) && v.gradient == 1);
        CHECK(values_at(report.result, 1, &v) && !v.gradient);
        CHECK(values_at(report.result, 2, &v) && v.gradient == 2);
        CHECK(values_at(report.result, 3, &v) && v.underline.gradient == 3);
        CHECK(values_at(report.result, 4, &v) && v.gradient == 1);
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* A text line takes no cap, join or arrowhead, a positive width, and a line's name only when
     * every part it writes is a text line's. */
    static const char *const refused[] = {
        "\\paginate(s){\\format(underline: (cap: round)){x}}\n",
        "\\paginate(s){\\format(strike: (end: arrow)){x}}\n",
        "\\paginate(s){\\format(overline: (width: 0pt)){x}}\n",
        "\\paginate(s){\\format(underline: (width: 0pt)){x}}\n",
        "\\paginate(s){\\format(underline: (width: 2pt - 0.1em)){x}}\n",
        "\\paginate(s){\\format(underline: 2pt){x}}\n",
        "\\let(l: (width: 1pt, end: arrow))\n\\paginate(s){\\format(underline: l){x}}\n"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(story_report(&f, refused[i], &graph, &report));
        CHECK(not_as_written(LITRYN_OK, &report));
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS text lines: underline paints, widths and offsets merge by part; other parts refuse");
    return true;
}

/* `text-stroke` (LANGUAGE §5, §6): a paint, a line's name or a record of paint, width and join,
 * merging by part with the stroke it overrides, inherited, `none` removing it; a paint left out is
 * the text's colour (zero here). Typography folds how it prints: `overprint: stroke` or `both`
 * overprints it, anything else (unset too) knocks it out. */
static bool text_strokes(void)
{
    fixture f = {0};
    litryn_publishing_report graph = {0};
    litryn_document_report report = {0};
    litryn_typography_values v;
    CHECK(story_report(&f,
                       "\\let(edge: (paint: (r: 0, g: 0, b: 255), width: 0.5pt))\n"
                       "\\paginate(s){\\format(text-stroke: edge){a \\format(text-stroke: "
                       "(width: 2pt, join: bevel)){b} \\format(text-stroke: none){c}} "
                       "\\format(text-stroke: (join: round), overprint: both){d}}\n",
                       &graph, &report));
    CHECK(report.result);
    litryn_u32 color;
    litryn_ink ink;
    CHECK(values_at(report.result, 0, &v) && v.stroked &&
          v.text_stroke.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.text_stroke.set == LITRYN_TYPOGRAPHY_LINE_WIDTH &&
          v.text_stroke.width.absolute.numerator == 1 &&
          v.text_stroke.width.absolute.denominator == 144);
    CHECK(litryn_typography_stroke_printed(&v, &color, &ink) &&
          color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) && (ink.flags & LITRYN_INK_KNOCKOUT) &&
          !(ink.flags & LITRYN_INK_OVERPRINT));
    CHECK(values_at(report.result, 2, &v) && v.stroked &&
          v.text_stroke.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.text_stroke.set == (LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_JOIN) &&
          v.text_stroke.join == LITRYN_LINE_JOIN_BEVEL &&
          v.text_stroke.width.absolute.numerator == 1 &&
          v.text_stroke.width.absolute.denominator == 36);
    CHECK(values_at(report.result, 4, &v) && !v.stroked);
    CHECK(values_at(report.result, 6, &v) && v.stroked && !v.text_stroke.color &&
          v.text_stroke.join == LITRYN_LINE_JOIN_ROUND);
    /* No paint, no colour: the built-in black by name, overprinting as `both` says. */
    CHECK(litryn_typography_stroke_printed(&v, &color, &ink) &&
          color == LITRYN_TYPOGRAPHY_COLOR_SET && (ink.flags & LITRYN_INK_BLACK) &&
          (ink.flags & LITRYN_INK_OVERPRINT) && !(ink.flags & LITRYN_INK_KNOCKOUT));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* Its width may be an em, kept as written: a name's too, whose line no frame's stroke takes. */
    CHECK(story_report(&f,
                       "\\let(pen: (width: 0.05em))\n"
                       "\\paginate(s){\\format(text-stroke: pen, underline: (offset: 0.2em)){a}}\n",
                       &graph, &report));
    CHECK(report.result && values_at(report.result, 0, &v) && v.stroked &&
          !v.text_stroke.width.absolute.numerator && v.text_stroke.width.em.numerator == 1 &&
          v.text_stroke.width.em.denominator == 20 && v.underline.offset.em.denominator == 5);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* A text-stroke takes no dash, cap, alignment, offset or arrowhead, a positive width, no
     * Boolean and a paint that is a colour, and a line's name only when every part it writes is
     * a text-stroke's. */
    static const char *const refused[] = {
        "\\paginate(s){\\format(text-stroke: (dash: [1pt, 1pt])){x}}\n",
        "\\paginate(s){\\format(text-stroke: (cap: round)){x}}\n",
        "\\paginate(s){\\format(text-stroke: (position: outside)){x}}\n",
        "\\paginate(s){\\format(text-stroke: (offset: 1pt)){x}}\n",
        "\\paginate(s){\\format(text-stroke: (end: arrow)){x}}\n",
        "\\paginate(s){\\format(text-stroke: (width: 0pt)){x}}\n",
        "\\paginate(s){\\format(text-stroke: (width: -1em)){x}}\n",
        "\\paginate(s){\\format(text-stroke: true){x}}\n",
        "\\paginate(s){\\format(text-stroke: 2pt){x}}\n",
        "\\paginate(s){\\format(text-stroke: (paint: \\linear-gradient([black, white]))){x}}\n",
        "\\let(l: (width: 1pt, dash: [1pt]))\n\\paginate(s){\\format(text-stroke: l){x}}\n",
        /* A text-stroke has one colour: a named line painting a gradient is out of range. */
        ("\\let(l: (paint: \\linear-gradient([black, white]), width: 1pt))\n"
         "\\paginate(s){\\format(text-stroke: l){x}}\n")};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(story_report(&f, refused[i], &graph, &report));
        CHECK(not_as_written(LITRYN_OK, &report));
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    /* Lua's text_stroke (LANGUAGE §9) is source's: a line's name, a record merging by part
     * over the stroke the text inherits and 'none' resolve as above. */
    CHECK(story_report(
        &f,
        "\\let(edge: (paint: (r: 0, g: 0, b: 255), width: 0.5pt))\n"
        "\\command(e, takes: inline){ return doc.format{text_stroke = 'edge', "
        "body = doc.forward(body)} }\n"
        "\\command(w, takes: inline){ return doc.format{text_stroke = {width = 2 * pt, "
        "join = 'bevel'}, body = doc.forward(body)} }\n"
        "\\command(n, takes: inline){ return doc.format{text_stroke = 'none', "
        "body = doc.forward(body)} }\n"
        "\\paginate(s){\\e{a \\w{b} \\n{c}}}\n",
        &graph, &report));
    CHECK(report.result);
    CHECK(values_at(report.result, 0, &v) && v.stroked &&
          v.text_stroke.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.text_stroke.set == LITRYN_TYPOGRAPHY_LINE_WIDTH &&
          v.text_stroke.width.absolute.numerator == 1 &&
          v.text_stroke.width.absolute.denominator == 144);
    CHECK(values_at(report.result, 2, &v) && v.stroked &&
          v.text_stroke.color == (LITRYN_TYPOGRAPHY_COLOR_SET | 0x0000ffu) &&
          v.text_stroke.set == (LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_JOIN) &&
          v.text_stroke.join == LITRYN_LINE_JOIN_BEVEL &&
          v.text_stroke.width.absolute.numerator == 1 &&
          v.text_stroke.width.absolute.denominator == 36);
    CHECK(values_at(report.result, 4, &v) && !v.stroked);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* What source's text-stroke refuses by name, Lua's does where the text is realized: an
     * unknown name, a gradient, a line with a part no text-stroke takes, and a line as a paint. */
    static const char *const names[] = {"'nosuch'", "'tide'", "'dashed'", "{paint = 'edge'}"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        char text[1024];
        CHECK(snprintf(text, sizeof(text),
                       "\\let(edge: (paint: (r: 0, g: 0, b: 255), width: 0.5pt), "
                       "dashed: (width: 1pt, dash: [1pt]), "
                       "tide: \\linear-gradient([black, white]))\n"
                       "\\command(e, takes: inline){ return doc.format{text_stroke = %s, "
                       "body = doc.forward(body)} }\n"
                       "\\paginate(s){\\e{x}}\n",
                       names[i]) > 0);
        CHECK(story_report(&f, text, &graph, &report));
        CHECK(not_as_written(LITRYN_OK, &report));
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS text-strokes: paint, width and join merge by part, none removes, overprint folds; "
         "other parts refuse; Lua's resolve as source's");
    return true;
}

/* An element's own `style:` (LANGUAGE §6, step 2) comes before its `for:` styles, per
 * property: what it leaves unset still comes from them, and the native heading look fills the
 * rest. */
static bool own_styles(void)
{
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f,
                       "\\style(appendix, italic: true, font-size: 14pt)\n"
                       "\\style(for: \\heading, font-size: 30pt, color: (r: 255, g: 0, b: 0))\n"
                       "\\style(quiet, color: (r: 0, g: 128, b: 0))\n"
                       "\\style(for: \\link, color: (r: 0, g: 0, b: 255), underline: true)\n"
                       "\\paginate(s){\\heading(style: appendix){H}\n"
                       "\\link(\"https://e.org\", style: quiet){L}}\n",
                       &graph, &report));
    CHECK(report.result);
    litryn_typography_values v;
    CHECK(values_at(report.result, 0, &v) && v.font_size.absolute.numerator == 7 &&
          v.font_size.absolute.denominator == 36 && v.style == LITRYN_TYPOGRAPHY_ITALIC &&
          (v.color & 0xffffffu) == 0xff0000u && v.weight == LITRYN_TYPOGRAPHY_BOLD);
    CHECK(values_at(report.result, 1, &v) && (v.color & 0xffffffu) == 0x008000u &&
          (v.decoration & LITRYN_TYPOGRAPHY_UNDERLINE));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* Code takes its own style over its `for:` style too. */
    CHECK(story_report(&f,
                       "\\style(code, font-size: 9pt)\n"
                       "\\style(for: \\verb, font-size: 10pt, italic: true)\n"
                       "\\paginate(s){\\verb(style: code)[[ab]]}\n",
                       &graph, &report));
    CHECK(report.result);
    CHECK(values_at(report.result, 0, &v) && v.font_size.absolute.numerator == 1 &&
          v.font_size.absolute.denominator == 8 && v.style == LITRYN_TYPOGRAPHY_ITALIC);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* A name no declaration gives is located at the name, for `style:` as for \\format. */
    static const struct
    {
        const char *body, *at, *says;
    } refused[] = {
        {"\\heading(style: nosuch){T}", "nosuch", "no style has this name"},
        {"\\link(\"https://e.org\", style: nosuch){a}", "nosuch", "no style has this name"},
        {"\\format(nosuch){a}", "nosuch", "no style has this name"},
        {"\\heading(style: 3){T}", "3", "does not take this value"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char text[160];
        snprintf(text, sizeof(text), "\\paginate(s){%s}\n", refused[i].body);
        CHECK(story_report(&f, text, &graph, &report));
        CHECK(problem_says(&report, (size_t)(strstr(text, refused[i].at) - text), refused[i].says));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS own style: before for: styles per property, the native look filling the rest");
    return true;
}

/* An element matches as many `for:` styles as are declared: twenty for every heading, each refining
 * the one before, past the handful kept in place; the last sets the size of both headings, the
 * second taking the matches where the first left them. */
static bool many_for_styles(void)
{
    char text[4096];
    int used = snprintf(text, sizeof(text), "\\style(h0, for: \\heading, font-size: 10pt)\n");
    for (int i = 1; i < 20 && used > 0 && (size_t)used < sizeof(text); ++i)
    {
        used += snprintf(text + used, sizeof(text) - (size_t)used,
                         "\\style(h%d, base: h%d, for: \\heading, font-size: %dpt)\n", i, i - 1,
                         10 + i);
    }
    CHECK(used > 0 && (size_t)used < sizeof(text));
    used += snprintf(text + used, sizeof(text) - (size_t)used,
                     "\\paginate(s){\\heading{One}\n\\heading{Two}}\n");
    CHECK(used > 0 && (size_t)used < sizeof(text));
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f, text, &graph, &report));
    CHECK(report.result);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_typography_values v;
        CHECK(values_at(report.result, i, &v) && v.font_size.absolute.numerator == 29 &&
              v.font_size.absolute.denominator == 72);
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS twenty for: styles on each heading, the last refining all the others");
    return true;
}

/* What each element's indents are added to (LANGUAGE "Indents"), an element of each kind in one of
 * each: an item's and a quote's to those they stand in, whether a \\block, the text or the document
 * set them; a \\block's to those of an item or a quote round it alone, through any \\blocks between
 * them. What sets none stands where the scope round it does, and in a table's cell all begin anew.
 */
static bool enclosing_indents(void)
{
#define IN "start-indent: 0.5in, end-indent: 0.75in"

    static const struct
    {
        const char *open, *close;
    } around[] = {{"\\document(" IN ")\n\\paginate(s){", "}\n"},
                  {"\\style(t, " IN ")\n\\paginate(s, text-style: t){", "}\n"},
                  {"\\paginate(s){\\block(" IN "){", "}}\n"},
                  {"\\paginate(s){\\block(" IN "){Text.\n\n\\block(leading: 15pt){", "}}}\n"},
                  {"\\paginate(s){\\list{\\item{", "}}}\n"},
                  {"\\paginate(s){\\quote{", "}}\n"},
                  {"\\paginate(s){\\block(" IN "){\\quote{", "}}}\n"},
                  {"\\paginate(s){\\list{\\item{\\block(" IN "){", "}}}}\n"},
                  {"\\paginate(s){\\list{\\item{\\block(leading: 15pt){", "}}}}\n"},
                  {"\\paginate(s){\\block(" IN "){\\table{\\row{\\cell{", "}}}}}\n"}};

#undef IN

    /* The start and the end indent of `x.`, in quarter inches, in each of those: 23 is 0.5in and
     * 0.75in. */
    enum
    {
        AROUND = sizeof(around) / sizeof(*around)
    };

    static const struct
    {
        const char *text;
        unsigned char at[AROUND];
    } rows[] = {
        {"x.", {23, 23, 23, 23, 10, 11, 34, 33, 10, 0}},
        {"\\block(leading: 15pt){x.}", {23, 23, 23, 23, 10, 11, 34, 33, 10, 0}},
        {"\\heading{x.}", {23, 23, 23, 23, 10, 11, 34, 33, 10, 0}},
        {"\\block(start-indent: 0.25in, end-indent: 0.25in){x.}",
         {11, 11, 11, 11, 21, 22, 45, 21, 21, 11}},
        {"\\block(start-indent: 0pt, end-indent: 0pt){x.}", {0, 0, 0, 0, 10, 11, 34, 10, 10, 0}},
        {"\\list{\\item{x.}}", {33, 33, 33, 33, 20, 21, 44, 43, 20, 10}},
        {"\\list(start-indent: 0.5in, end-indent: 0.25in){\\item{x.}}",
         {44, 44, 44, 44, 31, 32, 55, 54, 31, 21}},
        {"\\block(start-indent: 0pt, end-indent: 0pt){\\list{\\item{x.}}}",
         {10, 10, 10, 10, 20, 21, 44, 20, 20, 10}},
        {"\\quote{x.}", {34, 34, 34, 34, 21, 22, 45, 44, 21, 11}},
        {"\\quote(start-indent: 0pt, end-indent: 0pt){x.}",
         {23, 23, 23, 23, 10, 11, 34, 33, 10, 0}},
        {"\\list{\\item{\\list{\\item{x.}}}}", {43, 43, 43, 43, 30, 31, 54, 53, 30, 20}},
        {"\\quote{\\quote{x.}}", {45, 45, 45, 45, 32, 33, 56, 55, 32, 22}},
        {"\\quote{\\block(start-indent: 0.5in){\\list{\\item{x.}}}}",
         {64, 64, 64, 64, 51, 52, 75, 74, 51, 41}}};

    size_t failed = 0;
    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows) * AROUND; ++i)
    {
        char source[400];
        const size_t k = i % AROUND;
        const char *const text = rows[i / AROUND].text;
        const int used =
            snprintf(source, sizeof(source), "%s%s%s", around[k].open, text, around[k].close);
        CHECK(used > 0 && (size_t)used < sizeof(source));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report report;
        CHECK(story_report(&f, source, &graph, &report));
        CHECK(report.result);
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK);
        /* `x.` is the last paragraph. */
        CHECK(view.paragraph_count);
        const litryn_text_paragraph_record *const x =
            litryn_text_paragraph_of(&view, view.paragraph_count - 1);
        const litryn_quantity_length at[2] = {x->paragraph_defaults->start_indent,
                                              x->paragraph_defaults->end_indent};
        const unsigned want[2] = {rows[i / AROUND].at[k] / 10u, rows[i / AROUND].at[k] % 10u};
        for (size_t e = 0; e < 2; ++e)
        {
            if (want[e] ? at[e].absolute.numerator * 4 != want[e] * at[e].absolute.denominator
                        : at[e].absolute.numerator != 0)
            {
                fprintf(stderr, "%s  the %s indent is %llu/%llu in, not %u/4\n", source,
                        e ? "end" : "start", (unsigned long long)at[e].absolute.numerator,
                        (unsigned long long)at[e].absolute.denominator, want[e]);
                ++failed;
            }
        }
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    CHECK(!failed);
    puts("PASS an item's and a quote's indents are added to those they stand in, a block's to an "
         "item's or a quote's round it");
    return true;
}

/* \\quote indents its paragraphs by a step, 0.25in unless a `for: \\quote` style sets one, and
 * its styles reach only its own text. */
static bool quote_blocks(void)
{
    static const char *const sources[] = {
        "\\paginate(s){Before.\n"
        "\n"
        "\\quote{Quoted.\n"
        "\n"
        "Again.}\n"
        "\n"
        "After.}\n",
        "\\style(for: \\quote, start-indent: 0.5in, italic: true)\n"
        "\\paginate(s){Before.\n"
        "\n"
        "\\quote{Quoted.\n"
        "\n"
        "Again.}\n"
        "\n"
        "After.}\n"};
    static const litryn_u64 step[] = {4, 2}; /* 1/4in, 1/2in */
    for (size_t i = 0; i < 2; ++i)
    {
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report report;
        CHECK(story_report(&f, sources[i], &graph, &report));
        CHECK(report.result);
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK);
        CHECK(view.paragraph_count == 4);
        for (size_t p = 0; p < 4; ++p)
        {
            const litryn_quantity_length indent =
                litryn_text_paragraph_of(&view, p)->paragraph_defaults->start_indent;
            const bool quoted = p == 1 || p == 2;
            CHECK(quoted ? indent.absolute.numerator == 1 && indent.absolute.denominator == step[i]
                         : indent.absolute.numerator == 0);
        }
        litryn_typography_values v;
        CHECK(values_at(report.result, 7, &v)); /* "Quoted." */
        CHECK((v.style == LITRYN_TYPOGRAPHY_ITALIC) == (i == 1));
        CHECK(values_at(report.result, 0, &v) && v.style != LITRYN_TYPOGRAPHY_ITALIC);
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS \\quote indents its paragraphs by a step its styles may set");
    return true;
}

/* A `label-style:` naming no style is a problem at that name where the element writes it (a
 * caption's on its figure), not at the whole element. */
static bool unknown_label_style_at_its_name(void)
{
    static const char figure[] = "\\paginate(s){\\figure(label-style: missing){"
                                 "\\rectangle(width: 1in, height: 1in)\\caption{Ford.}}}\n";
    static const char *const sources[] = {
        "\\paginate(s){\\heading(numbering: arabic, label-style: missing){Tides}}\n",
        figure,
        "\\paginate(s){\\list(kind: numbered, label-style: missing){\\item{One}}}\n",
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(*sources); ++i)
    {
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report report;
        CHECK(story_report(&f, sources[i], &graph, &report));
        CHECK(problem_at(&report, (size_t)(strstr(sources[i], "missing") - sources[i])));
        litryn_document_destroy(report.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    puts("PASS an unknown label style written on an element is a problem at its name");
    return true;
}

#if LITRYN_TEST_LINEBREAK
/* A stub font and shaper for line-break analysis: every scalar one glyph. */
static litryn_result stub_font(void *user, const litryn_typesetting_font_request *q,
                               litryn_typesetting_font *out)
{
    (void)user;
    (void)q;
    *out = (litryn_typesetting_font){.found = true, .face = {.value = 1}};
    return LITRYN_OK;
}

static litryn_result stub_shape(void *user, const litryn_typesetting_shape_request *q,
                                litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    (void)user;
    litryn_typesetting_shaper_glyph glyphs[256];
    size_t count = 0, start = 0;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < q->logical_length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, litryn_typesetting_shape_text(q)[i]))
        {
            if (count == 256)
            {
                return LITRYN_ERROR_LIMIT;
            }
            glyphs[count++] =
                (litryn_typesetting_shaper_glyph){.glyph = litryn_utf8_decoded_scalar(&decoder),
                                                  .cluster_start = start,
                                                  .x_advance = 500};
            start = i + 1;
        }
    }
    *accepted = true;
    return emit(sink, glyphs, count, 1000, 0);
}

/* Every source byte's place in a story whose first paragraph holds 40 notes, whose bodies the
 * realization enters after the text: the text after a mark is the text's, not past the bodies
 * before it, each read by halving over the spans and one note body and paragraph at most, as many
 * mappings as with one note; against every mapping read. */
static bool note_source_positions(void)
{
    char source[4096];
    size_t n = (size_t)snprintf(source, sizeof(source), "\\paginate(s){Start");
    for (size_t k = 0; k < 40; ++k)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n, " w%zu\\footnote{Note %zu.}", k, k);
    }
    n += (size_t)snprintf(source + n, sizeof(source) - n,
                          " tail.\n\nAfter\\footnote{Last.} end.}\n");
    CHECK(n < sizeof(source));
    fixture f;
    litryn_publishing_report graph = {0};
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report) && report.result);
    const litryn_text_itemization *items =
        litryn_content_realization_items(litryn_document_realization(report.result));
    litryn_text_itemization_view v;
    /* The text's two paragraphs, and each body's: one run in the document's order, and a second
     * for the bodies. */
    CHECK(litryn_text_itemization_get(items, &v) == LITRYN_OK && v.chunk_count >= 43);
    size_t halvings = 2;
    for (size_t k = v.chunk_count * v.chunk_count; k; k /= 2)
    {
        ++halvings;
    }
    /* The two chunks with most mappings: what one lookup reads at most besides halving. */
    size_t most[2] = {0, 0};
    litryn_text_cursor chunks = {0};
    for (size_t i = 0; i < v.chunk_count; ++i)
    {
        const size_t m = litryn_text_place_at(&chunks, v.chunks, i)->chunk->mapping_count;
        if (m > most[0])
        {
            most[1] = most[0];
            most[0] = m;
        }
        else if (m > most[1])
        {
            most[1] = m;
        }
    }
    const char *tail = strstr(source, " tail.");
    for (size_t at = 0; at <= n + 1; ++at)
    {
        size_t expected = 0;
        size_t latest = 0;
        bool starts = false;
        bool ends = false;
        for (size_t i = 0; i < v.mapping_count; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_get(&v, i);
            if (m.origin.source_entry || !m.origin.length)
            {
                continue;
            }
            ends = ends || m.origin.start + m.origin.length >= at;
            if (m.origin.start <= at)
            {
                const size_t into = at - m.origin.start;
                const size_t place =
                    m.logical_start + (into < m.logical_length ? into : m.logical_length);
                if (!starts || m.origin.start > latest ||
                    (m.origin.start == latest && place > expected))
                {
                    expected = place;
                    latest = m.origin.start;
                }
                starts = true;
            }
        }
        size_t position = 0;
        size_t visited = 0;
        const bool found = litryn_text_source_position(v.chunks, at, &position, &visited);
        CHECK(found == (starts && ends) && (!found || position == expected) &&
              visited <= halvings + most[0] + most[1]);
        size_t read = 0;
        CHECK(litryn_text_source_position_read_all(v.chunks, at, &read) == found &&
              (!found || read == position));
        if (at == (size_t)(tail - source) + 2)
        {
            /* "tail" is the first paragraph's, before every body. */
            CHECK(found && position >= litryn_text_paragraph_get(&v, 0).logical_start &&
                  position < litryn_text_paragraph_get(&v, 0).logical_start +
                                 litryn_text_paragraph_get(&v, 0).logical_length &&
                  text_reads(&v, position - 1, "tail", 4));
        }
    }
    litryn_document_destroy(report.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    /* Bodies laid after the text order their spans by merging: a failed allocation anywhere,
     * that one's included, leaves nothing and no report. */
    static const char few[] = "\\paginate(s){A\\footnote{One.} b\\footnote{Two.} c.\n\n"
                              "D\\footnote{Three.} e.}\n";
    CHECK(create(&f, few, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    test_allocator_state state = {0};
    CHECK(litryn_document_evaluate(test_allocator_make(&state), &request, &report) == LITRYN_OK &&
          report.result);
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)), &v) ==
              LITRYN_OK &&
          v.chunk_count >= 5);
    const size_t attempts = state.attempts;
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        litryn_document_report sentinel = {.outcome = LITRYN_DOCUMENT_REALIZATION,
                                           .result = (void *)(uintptr_t)1};
        report = sentinel;
        CHECK(litryn_document_evaluate(test_allocator_make(&state), &request, &report) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !memcmp(&report, &sentinel, sizeof(report)) && state.live_count == 0 &&
              !state.metadata_error);
    }
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS a source byte after a note's mark lies in the text, read by halving whatever the "
         "notes before it");
    return true;
}

/* A note's mark at the edge of a \\nobreak body (LANGUAGE "its edges stay as they are"): the breaks
 * beside the body stay, whether the mark ends the body or follows it, and those inside it go. Each
 * case's first paragraph, its optional breaks' boundaries. */
static bool nobreak_note_marks(void)
{
    static const struct
    {
        const char *body, *text;
        size_t count, boundaries[4];
    } cases[] = {
        {"ab\\footnote{x}\u2014cd", "ab1\u2014cd", 3, {3, 6, 8}},
        {"\\nobreak{ab\\footnote{x}}\u2014cd", "ab1\u2014cd", 3, {3, 6, 8}},
        {"ab\\footnote{x}\u2014\\nobreak{cd}", "ab1\u2014cd", 3, {3, 6, 8}},
        {"\\nobreak{ab\\footnote{x}\u2014cd}", "ab1\u2014cd", 1, {8}},
        {"\\nobreak{ab\\footnote{x}} cd", "ab1 cd", 2, {4, 6}},
        {"\\nobreak{ab\\footnote{x} cd}", "ab1 cd", 1, {6}},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source), "\\paginate(s){%s}\n", cases[k].body) <
              (int)sizeof(source));
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report report;
        CHECK(story_report(&f, source, &graph, &report) && report.result);
        const litryn_text_itemization *items =
            litryn_content_realization_items(litryn_document_realization(report.result));
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(items, &view) == LITRYN_OK && view.paragraph_count);
        const size_t length = strlen(cases[k].text);
        CHECK(litryn_text_paragraph_get(&view, 0).logical_length == length &&
              text_reads(&view, litryn_text_paragraph_get(&view, 0).logical_start, cases[k].text,
                         length));
        litryn_typesetting_request shape = {
            .itemization = items, .resolve_font = stub_font, .shape = stub_shape};
        litryn_typesetting_report shaped;
        CHECK(litryn_typesetting_shape(litryn_allocator_system(), &shape, &shaped) == LITRYN_OK &&
              shaped.outcome == LITRYN_TYPESETTING_SHAPED);
        litryn_typesetting_view v;
        CHECK(test_fill_breaks(&shaped, &v));
        size_t found = 0;
        bool same = true;
        for (size_t i = 0; i < test_break_count(&v); ++i)
        {
            const size_t boundary = test_break_at(&v, i).logical_boundary;
            if (boundary > length)
            {
                continue; /* The note's own paragraph. */
            }
            same &= found < cases[k].count && boundary == cases[k].boundaries[found];
            ++found;
        }
        if (!same || found != cases[k].count)
        {
            fprintf(stderr, "%s:", cases[k].body);
            for (size_t i = 0; i < test_break_count(&v); ++i)
            {
                fprintf(stderr, " %zu", test_break_at(&v, i).logical_boundary);
            }
            fputc('\n', stderr);
        }
        CHECK(same && found == cases[k].count);
        litryn_typesetting_destroy(shaped.result);
        litryn_document_destroy(report.result);
        litryn_publishing_destroy(graph.result);
        destroy(&f);
    }
    puts("PASS a note's mark at a \\nobreak body's edge keeps the breaks beside the body; those "
         "inside go");
    return true;
}
#else
static bool nobreak_note_marks(void)
{
    return true; /* No line-break analysis in this build. */
}
#endif

/* `label-separator:` (LANGUAGE §8): the text between a caption's label and its text, ". " unless
 * set, from the caption's own option, its `style:` chain or a `for: \\caption` style; a value out
 * of range stands in at the default. A reference and the contents show the label alone. */
static bool caption_separators(void)
{
    static const char source[] =
        "\\style(dash, label-separator: \" \u2014 \")\n"
        "\\style(for: \\caption, label-separator: \": \")\n"
        "\\paginate(s){\\figure(id: ford){\\rectangle(width: 1in, height: 1in, fill: black)"
        "\\caption{Ford.}}\n"
        "\n"
        "\\figure{\\rectangle(width: 1in, height: 1in, fill: black)\\caption(style: dash){Weir.}}\n"
        "\n"
        "\\figure{\\rectangle(width: 1in, height: 1in, fill: black)\\caption(label-separator: "
        "\"\"){Mill.}}\n"
        "\n"
        "\\figure{\\rectangle(width: 1in, height: 1in, fill: black)\\caption(label-separator: "
        "3){Lock.}}\n"
        "\n"
        "\\table{\\caption{Tides.}\\row{\\cell{x}}}\n"
        "\n"
        "See \\ref(ford).}\n";
    fixture f;
    litryn_publishing_report graph = {0};
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    static const char *const shown[] = {"Figure 1: Ford.", "Figure 2 \u2014 Weir.",
                                        "Figure 3Mill.",   "Figure 4. Lock.",
                                        "Table 1: Tides.", "See Figure 1."};
    for (size_t k = 0; k < sizeof(shown) / sizeof(*shown); ++k)
    {
        bool found = false;
        for (size_t p = 0; p < view.paragraph_count && !found; ++p)
        {
            const litryn_text_paragraph q_at = litryn_text_paragraph_get(&view, p);
            const litryn_text_paragraph *q = &q_at;
            found = q->logical_length >= strlen(shown[k]) &&
                    text_reads(&view, q->logical_start, shown[k], strlen(shown[k]));
        }
        CHECK(found);
    }
    /* The value out of range is located at its bytes. */
    const litryn_semantic_index *index = litryn_publishing_semantics(graph.result);
    const size_t at = (size_t)(strstr(source, "separator: 3") - source) + 11;
    size_t located = 0;
    litryn_semantic_records_cursor read = {0};
    for (size_t k = 0; index && k < litryn_semantic_issue_count(index); ++k)
    {
        const litryn_semantic_issue issue = litryn_semantic_issue_at(index, &read, k);
        located += issue.kind == LITRYN_SEMANTIC_LABEL_OPTION &&
                   issue.code == LITRYN_SEMANTIC_SEPARATOR_CODE && issue.origin.start == at &&
                   issue.origin.length == 1;
    }
    CHECK(located == 1);
    litryn_document_destroy(report.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS a caption's label separator comes from it, its style or for: \\caption, a full stop "
         "and a space unless set; a reference shows the label alone");
    return true;
}

/* Which paragraphs take no first indent they inherit (LANGUAGE §4 "Indents"): the first of the
 * text and of a footnote, one directly after a heading or after an element whose `indent-next` is
 * false (its own, its style's or its `for:` style's), figures and notes between passed over; not
 * one whose own block writes a first indent, nor one after an element left true. */
static bool indent_next_paragraphs(void)
{
    static const char source[] =
        "\\style(own, first-indent: 4em)\n"
        "\\style(flush, indent-next: false)\n"
        "\\style(for: \\table, indent-next: false)\n"
        "\\paginate(s){Opening.\\footnote{Note first.\n\nNote second.}\n\n"
        "Second.\n\n"
        "\\heading{Head}\n\n"
        "\\figure{\\rectangle(width: 1in, height: 1in, fill: black)\\caption{Cap.}}\n\n"
        "Past the figure.\n\n"
        "\\block(own){Own.}\n\n"
        "\\heading(indent-next: true){Kept}\n\n"
        "After true.\n\n"
        "\\block(flush){Flush.}\n\n"
        "After flush.\n\n"
        "\\quote{Quoted.}\n\n"
        "After the quote.\n\n"
        "\\table{\\row{a|b}}\n\n"
        "After the table.\n\n"
        "\\list(indent-next: false){\\item{One}}\n\n"
        "After the list.\n\n"
        "Plain.}\n";

    static const struct
    {
        const char *text;
        bool unindented;
    } expected[] = {{"Opening.", true},
                    {"Note first.", true},
                    {"Note second.", false},
                    {"Second.", false},
                    {"Head", false},
                    {"Past the figure.", true},
                    {"Own.", false},
                    {"Kept", false},
                    {"After true.", false},
                    {"Flush.", false},
                    {"After flush.", true},
                    {"Quoted.", false},
                    {"After the quote.", false},
                    {"After the table.", true},
                    {"One", false},
                    {"After the list.", true},
                    {"Plain.", false}};

    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    CHECK(report.result);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    size_t found = 0;
    for (size_t k = 0; k < sizeof(expected) / sizeof(*expected); ++k)
    {
        const size_t n = strlen(expected[k].text);
        for (size_t p = 0; p < view.paragraph_count; ++p)
        {
            const litryn_text_paragraph q_at = litryn_text_paragraph_get(&view, p);
            const litryn_text_paragraph *q = &q_at;
            if (q->record->list_marker || q->logical_length < n ||
                !text_reads(&view, q->logical_start, expected[k].text, n))
            {
                continue;
            }
            if (q->record->unindented != expected[k].unindented)
            {
                fprintf(stderr, "indent after: \"%s\" unindented %d\n", expected[k].text,
                        (int)q->record->unindented);
            }
            CHECK(q->record->unindented == expected[k].unindented);
            ++found;
            break;
        }
    }
    CHECK(found == sizeof(expected) / sizeof(*expected));
    litryn_document_destroy(report.result);
    litryn_publishing_destroy(graph.result);
    destroy(&f);
    puts("PASS indent-next: the first paragraph of a text and of a footnote, and one after a "
         "heading "
         "or an element saying false, past figures and notes, take no inherited first indent");
    return true;
}

/* The paragraphs that go on from the one before a block inside them (LANGUAGE §12): `-` one that
 * begins of its own, `+` one after such a block, `=` one whose own text leads the block. Text in
 * an item after a list there goes on from the item's text, never from what stands before the
 * item's own list. */
static bool paragraphs_go_on(void)
{
    static const struct
    {
        const char *text;
        const char *goes_on; /* A character a paragraph, markers among them. */
    } cases[] = {
        {"one\n\\list{\\item{x}}\ntwo", "---="},
        {"one\n\n\\list{\\item{x}}\ntwo", "---+"},
        {"one\n\\list{\\item{x}}\n\ntwo", "----"},
        {"\\list{\\item{x}}\ntwo", "--+"},
        {"one\n\\list{\\item{two\n\\list{\\item{x}}\nthree}}\nfour", "-----=="},
        {"one\n\\list{\\item{two\n\n\\list{\\item{x}}\nthree}}\nfour", "-----+="},
        {"one\n\\list{\\item{\\list{\\item{x}}\nthree}}", "----+"},
        {"one\n\\list{\\item{two}\n\\item{\\list{\\item{x}}\nthree}}\nfour", "------+="},
        {"one\n\\list{\\item{two}\n\\item{three}}", "-----"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[256];
        char said[32] = {0};
        CHECK((size_t)snprintf(source, sizeof(source), "\\paginate(s){%s}\n", cases[i].text) <
              sizeof(source));
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report report;
        CHECK(story_report(&f, source, &graph, &report) && report.result);
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK &&
              view.paragraph_count < sizeof(said));
        for (size_t p = 0; p < view.paragraph_count; ++p)
        {
            const litryn_text_paragraph q = litryn_text_paragraph_get(&view, p);
            said[p] = !q.record->continues ? '-' : litryn_text_paragraph_led(&view, p) ? '=' : '+';
        }
        if (strcmp(said, cases[i].goes_on))
        {
            fprintf(stderr, "goes on: %s says %s, not %s\n", cases[i].text, said, cases[i].goes_on);
        }
        CHECK(!strcmp(said, cases[i].goes_on));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS text after a block goes on from the text of its own item before it");
    return true;
}

/* `label-style:` (LANGUAGE §8): a numbered element's label takes that style's text properties
 * over its own text's, written on the element or set by its kind's `for:` style; its text, and a
 * note's mark in the text (`mark-style:`'s), do not. */
static bool label_styles(void)
{
    static const char source[] =
        "\\style(num, color: (r: 255, g: 0, b: 0))\n"
        "\\style(for: \\heading(level: 1), numbering: \"Chapter {n}\", label-style: num)\n"
        "\\style(for: \\figure, label-style: num)\n"
        "\\paginate(s){\\heading{Tides}\n"
        "\n"
        "A\\footnote(label-style: num){Twice.}\n"
        "\n"
        "\\figure{\\rectangle(width: 1in, height: 1in, fill: black)\\caption{Ford.}}\n"
        "\n"
        "\\list(kind: numbered, label-style: num){\\item{One}}\n"
        "\n"
        "\\equation(numbering: arabic, label-style: num){x = 1}\n"
        "}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    CHECK(report.result);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);

    /* Each label's first byte and its text's, by the paragraph that starts with it. */
    static const struct
    {
        const char *label, *text;
    } labelled[] = {{"Chapter 1 ", "Tides"}, {"Figure 1. ", "Ford."}};

    static char whole[4096];
    CHECK(view.utf8_length < sizeof(whole));
    text_copy(&view, whole, sizeof(whole));
    size_t found = 0;
    for (size_t p = 0; p < view.paragraph_count; ++p)
    {
        const litryn_text_paragraph q_at = litryn_text_paragraph_get(&view, p);
        const litryn_text_paragraph *q = &q_at;
        const char *text = whole + q->logical_start;
        for (size_t k = 0; k < sizeof(labelled) / sizeof(*labelled); ++k)
        {
            const size_t n = strlen(labelled[k].label);
            litryn_typography_values v;
            if (q->logical_length < n || memcmp(text, labelled[k].label, n))
            {
                continue;
            }
            CHECK(values_at(report.result, q->logical_start, &v) &&
                  (v.color & 0xffffffu) == 0xff0000u);
            const char *body = strstr(text, labelled[k].text);
            CHECK(body && values_at(report.result, (size_t)(body - whole), &v) &&
                  (v.color & 0xffffffu) != 0xff0000u);
            ++found;
        }
    }
    CHECK(found == 2);
    /* The footnote's mark in the text is not its label; its label where its body is set is. */
    const char *mark = memchr(whole, 'A', view.utf8_length);
    litryn_typography_values v;
    CHECK(mark && values_at(report.result, (size_t)(mark - whole) + 1, &v) &&
          (v.color & 0xffffffu) != 0xff0000u);
    /* Its hanging labels: the footnote's where its body is set, the numbered item's. */
    size_t markers = 0;
    for (size_t p = 0; p < view.paragraph_count; ++p)
    {
        if (litryn_text_paragraph_of(&view, p)->list_marker)
        {
            CHECK(values_at(report.result, litryn_text_paragraph_get(&view, p).logical_start, &v) &&
                  (v.color & 0xffffffu) == 0xff0000u);
            ++markers;
        }
    }
    CHECK(markers == 2);
    /* The equation's number, at its line's end, and not its maths. */
    const char *number = strstr(whole, "(1)");
    CHECK(number && values_at(report.result, (size_t)(number - whole), &v) &&
          (v.color & 0xffffffu) == 0xff0000u);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts(
        "PASS a numbered element's label takes its label style, its text and a note's mark do not");
    return true;
}

/* Endnotes (LANGUAGE §8): each mark is its note's label, generated in the text where the note
 * is written, with `mark-style:` over the surrounding text; \\endnotes sets each body after its
 * label, hanging in an item's step, in the `for: \\endnote` style and never in the mark's own
 * formatting. Every body byte is shown once, where it is collected. */
static bool endnote_collection(void)
{
    static const char source[] = "\\style(mark, color: (r: 255, g: 0, b: 0))\n"
                                 "\\style(for: \\endnote, italic: true, mark-style: mark)\n"
                                 "\\paginate(s){A\\strong{b\\endnote{One.}} c\\endnote{Two.\n"
                                 "\n"
                                 "Three.}.\n"
                                 "\n"
                                 "\\endnotes\n"
                                 "}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    if (!report.result)
        fprintf(stderr, "endnotes: document=%u typography=%u\n", report.outcome,
                report.realization.typography_outcome);
    CHECK(report.result);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    static const char *const texts[] = {"Ab1 c2.", "1", "One.", "2", "Two.", "Three."};
    CHECK(view.paragraph_count == 6);
    for (size_t p = 0; p < 6; ++p)
    {
        const litryn_text_paragraph q_at = litryn_text_paragraph_get(&view, p);
        const litryn_text_paragraph *q = &q_at;
        const bool same = q->logical_length == strlen(texts[p]) &&
                          text_reads(&view, q->logical_start, texts[p], q->logical_length);
        if (!same)
            fprintf(stderr, "endnote paragraph %zu: %zu bytes\n", p, q->logical_length);
        CHECK(same && q->record->list_marker == (p == 1 || p == 3));
        const litryn_quantity_length indent = q->record->paragraph_defaults->start_indent;
        CHECK(p == 0 || p == 1 || p == 3 ||
              (indent.absolute.numerator == 1 && indent.absolute.denominator == 4));
    }
    litryn_typography_values v;
    /* The mark inside \\strong is bold as its text is, in the mark style's colour. */
    CHECK(values_at(report.result, 2, &v) && v.weight == LITRYN_TYPOGRAPHY_BOLD &&
          (v.color & 0xffffffu) == 0xff0000u && v.style != LITRYN_TYPOGRAPHY_ITALIC);
    CHECK(values_at(report.result, 5, &v) && (v.color & 0xffffffu) == 0xff0000u); /* Mark two. */
    /* The bodies take the endnote style, not the bold of the mark's place. */
    const size_t one = litryn_text_paragraph_get(&view, 2).logical_start;
    CHECK(values_at(report.result, one, &v) && v.style == LITRYN_TYPOGRAPHY_ITALIC &&
          v.weight != LITRYN_TYPOGRAPHY_BOLD && (v.color & 0xffffffu) != 0xff0000u);
    /* The bodies' text maps to the bytes written inside the notes. */
    size_t authored = 0;
    for (size_t i = 0; i < view.mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_get(&view, i);
        if (m.owner.domain == LITRYN_FLOW_AUTHORED && m.logical_start >= one &&
            m.origin.length == 4 && !memcmp(source + m.origin.start, "One.", 4))
        {
            ++authored;
        }
    }
    CHECK(authored == 1);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS endnotes: generated marks in the text, bodies collected after their labels");
    return true;
}

/* Indents (LANGUAGE §4) through the cascade: a style's first and end indents reach its
 * block's paragraphs, `base:` supplies what a style leaves unset, and a list's items take a `for:`
 * style's; a first indent more negative than the start indent it hangs into (none, or an item's
 * 0.25in step) is refused by typography at the paragraph that has it. */
static bool indent_cascade(void)
{
    static const char source[] =
        "\\style(book, first-indent: 0.25in, end-indent: 0.125in)\n"
        "\\style(hang, base: book, start-indent: 0.5in, first-indent: -0.5in)\n"
        "\\style(for: \\list, first-indent: -0.25in)\n"
        "\\paginate(s){\\block(book){Book.}\n"
        "\n"
        "\\block(hang){Hang.}\n"
        "\n"
        "\\list{\\item{Item.}}}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    CHECK(report.result);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    size_t seen = 0;
    for (size_t p = 0; p < view.paragraph_count; ++p)
    {
        const litryn_publishing_paragraph *d =
            litryn_text_paragraph_of(&view, p)->paragraph_defaults;
        if (litryn_text_paragraph_of(&view, p)->list_marker)
            continue;
        const litryn_quantity_length first = d->first_indent, end = d->end_indent;
        CHECK(d->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT));
        if (seen == 0) /* book */
            CHECK(!first.absolute.negative && first.absolute.denominator == 4 &&
                  end.absolute.denominator == 8);
        else if (seen == 1) /* hang: its own first indent, the book's end indent */
            CHECK(first.absolute.negative && first.absolute.denominator == 2 &&
                  end.absolute.denominator == 8 && d->start_indent.absolute.denominator == 2);
        else /* the item: the step it hangs into */
            CHECK(first.absolute.negative && first.absolute.denominator == 4 &&
                  d->start_indent.absolute.denominator == 4);
        ++seen;
    }
    CHECK(seen == 3);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    static const char *const refused[] = {
        "\\style(hang, first-indent: -6mm)\n\\paginate(s){First.\n\n\\block(hang){Hang.}}\n",
        "\\style(for: \\list, first-indent: -0.3in)\n\\paginate(s){\\list{\\item{Item.}}}\n"};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(story_report(&f, refused[i], &graph, &report));
        /* Its paragraph's call stands as its bytes (LANGUAGE "Problems and their stand-ins"). */
        const char *at = strstr(refused[i], i ? "\\item" : "\\block(hang)");
        CHECK(problem_says(&report, (size_t)(at - refused[i]), "start before its start edge"));
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS indents through the cascade: styles, base and for: styles supply them; a first "
         "indent past the start edge a problem at its paragraph");
    return true;
}

/* `takes:` and `returns:` (LANGUAGE §9): a blocks command stands on its own lines and an
 * inline body is one paragraph, decided before any Lua; an inline command whose result holds a
 * block is a problem at the call after it runs, but for one in the body of a note it makes. */
static bool call_kinds(void)
{
    static const char blocks[] =
        "\\command(big, returns: blocks){ return doc.heading({level = 1, body = 'H'}) }\n";
    static const char inline_heading[] =
        "\\command(big){ return doc.heading({level = 1, body = 'H'}) }\n";
    static const char takes[] =
        "\\command(wrap, takes: inline){ return doc.strong({body = body}) }\n";
    static const char beside_note[] =
        "\\command(big){ local h = doc.list{body = {doc.item{body = 'x'}}}\n"
        "  return doc.content{doc.footnote{body = 'n'}, h} }\n";

    static const struct
    {
        const char *declaration, *text, *says;
        unsigned code;
        size_t callbacks;
    } refused[] = {
        {blocks, "A \\big here.", "returns blocks", 3301, 0},
        {blocks, "\\strong{\\big}", "returns blocks", 3301, 0},
        {inline_heading, "A \\big here.", "returns inline text", 3037, 1},
        {beside_note, "A \\big here.", "returns inline text", 3037, 1},
        {takes, "A \\wrap{x\n\ny} here.", "takes inline text", 3301, 0},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char source[512];
        CHECK(snprintf(source, sizeof(source), "%s\n%s", refused[i].declaration, refused[i].text) >
              0);
        fixture f;
        CHECK(create(&f, source, 0));
        const litryn_document_request q = document_request(&f);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        const char *const text = source + strlen(refused[i].declaration) + 1;
        const char *const call = strstr(text, refused[i].declaration == takes ? "\\wrap" : "\\big");
        CHECK(call_in_error(&r, (size_t)(call - source), refused[i].code, refused[i].says) &&
              r.work.callbacks == refused[i].callbacks);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }

    static const struct
    {
        const char *declaration, *text;
    } admitted[] = {
        {blocks, "Before.\n\n\\big\n\nAfter."},
        {blocks, "Before.\n\n\\big"},
        {takes, "A \\wrap{x \\emph{y}} here."},
        {"\\command(pair, takes: blocks, returns: blocks){ return body }\n", "\\pair{x\n\ny}"},
    };

    for (size_t i = 0; i < sizeof(admitted) / sizeof(admitted[0]); ++i)
    {
        char source[512];
        CHECK(snprintf(source, sizeof(source), "%s\n%s", admitted[i].declaration,
                       admitted[i].text) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_report r;
        CHECK(document_success(&f, &r));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    puts("PASS takes: and returns: decide where a call stands and what its body and result hold");
    return true;
}

/* A command's call in text that fails, or that its signature or its place refuses, stands in for
 * itself (LANGUAGE "Problems and their stand-ins"): its bytes stand there with one problem that
 * says why, all else is set, wherever in text it is written. The limits are those of one call, as
 * every host asks. */
static bool failing_calls_stand_alone(void)
{
    static const struct
    {
        const char *declaration, *call, *at;
        unsigned code;
        const char *said;
    } calls[] = {
        {"\\command(x){ return nil }", "\\x", "\\x", 3037, "other than text or content"},
        {"\\command(x){ return 1 }", "\\x", "\\x", 3037, "other than text or content"},
        {"\\command(x){ return doc.heading{level = 1, body = 'H'} }", "\\x", "\\x", 3037,
         "returns inline text"},
        {"\\command(x){ return 'a', 'b' }", "\\x", "\\x", 3199, "more than one value"},
        {"\\command(x){ local t = nil return t.a }", "\\x", "\\x", 3199, "a nil value"},
        {"\\command(x){ while true do end }", "\\x", "\\x", 3435, "more steps than a call may"},
        {"\\command(x){ return ( }", "\\x", "\\x", 3199, "unexpected symbol"},
        {"\\command(x){ return doc.heading{level = 9, body = 'a'} }", "\\x", "\\x", 3199,
         "doc.heading was given something it does not take"},
        {"\\command(x){ return doc.text('\\255') }", "\\x", "\\x", 3199,
         "doc.text was given text that is not UTF-8"},
        {"\\command(x){ return doc.content{doc.text('a'), 7} }", "\\x", "\\x", 3199,
         "doc.content was given something it does not take"},
        {"\\command(x){ return doc.show(3 * mm + 1) }", "\\x", "\\x", 3199, "do not go together"},
        {"\\command(x, inputs: (n: 1)){ return 'a' }", "\\x(m: 2)", "m: 2", 3018, "accepts: n"},
        {"\\command(x, inputs: (n: length)){ return 'a' }", "\\x", "\\x", 3038, "`n` is required"},
        {"\\command(x, inputs: (n: 1)){ return 'a' }", "\\x(n: 2mm)", "\\x", 3038,
         "`n` expects a number"},
        {"\\command(x, inputs: (n: 1)){ return 'a' }", "\\x(n: 2, n: 3)", "\\x", 3038,
         "more than once"},
        {"\\command(x, inputs: (n: 1)){ return 'a' }", "\\x(3)", "\\x", 3038, "must be named"},
        {"\\command(x, inputs: (n: \\choice([a, b]))){ return 'a' }", "\\x(n: c)", "\\x", 3038,
         "must be one of: a, b"},
        {"\\command(x, inputs: (n: 1)){ return 'a' }", "\\x{Body}", "\\x", 3038, "takes no body"},
        {"\\command(x, takes: inline){ return body }", "\\x", "\\x", 3038, "takes a body: {...}"},
        {"\\command(x, inputs: (n: 1), subject: n, value: n * 4.5mm)", "\\x(2)", "\\x", 3301,
         "This is a value: command"},
        {"\\command(x, returns: length){ return 3 * mm }", "\\x", "\\x", 3301, "returns a value"},
    };

    static const struct
    {
        const char *before, *after;
    } places[] = {
        {"Before ", " after."},
        {"Before.\n\n", ""},
        {"\\heading{A ", " b}"},
        {"\\table{\\row{a ", " b | c}}"},
        {"\\list{\\item{A ", " b}\\item{C}}"},
        {"Text\\footnote{A ", " b} here."},
        {"\\figure{\\rectangle(width: 20mm, height: 5mm)\\caption{A ", " b}}"},
        {"Before \\strong{a ", " b} after."},
        {"Before \\y{a ", " b} after."},
    };

    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
    {
        for (size_t k = 0; k < sizeof(places) / sizeof(places[0]); ++k)
        {
            char source[1024];
            const int length =
                snprintf(source, sizeof(source),
                         "%s\n\\command(y, takes: inline){ doc.strong{body = body} }\n"
                         "\\paginate(s){%s%s%s\n\nNext words here.}\n",
                         calls[i].declaration, places[k].before, calls[i].call, places[k].after);
            CHECK(length > 0 && (size_t)length < sizeof(source));
            fixture f;
            CHECK(create(&f, source, 0));
            litryn_publishing_report graph = {0};
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    f.authored, NULL, NULL, &graph) == LITRYN_OK &&
                  graph.result);
            litryn_document_request q = document_unlimited(document_request(&f));
            q.document.publishing = graph.result;
            litryn_document_report r;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
            const char *const call = strstr(strstr(source, "\\paginate"), calls[i].call);
            const size_t at = (size_t)(strstr(call, calls[i].at) - source);
            litryn_text_itemization_view items;
            char shown[512] = {0};
            const bool alone =
                call_in_error(&r, at, calls[i].code, calls[i].said) &&
                litryn_text_itemization_get(
                    litryn_content_realization_items(litryn_document_realization(r.result)),
                    &items) == LITRYN_OK &&
                strstr(text_copy(&items, shown, sizeof(shown)), calls[i].call) &&
                strstr(shown, "Next words here.");
            if (!alone)
                fprintf(stderr, "call %zu at place %zu shows %s\n", i, k, shown);
            CHECK(alone);
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
        }
    }
    puts("PASS a command's call that fails or is refused stands as its bytes, one problem that "
         "says why, in every place of a text");
    return true;
}

/* Lua longer than one call may take is refused where it would run, by its own words: a call of such
 * a command stands for itself, and helpers are left out. A command nothing calls runs
 * nothing, however long it is. */
static bool lua_longer_than_a_call_takes(void)
{
    static const char lua[] = "-- Some words of what the Lua below is for.\n";
    static const char told[] = "Its Lua is longer than a call may take";

    static const struct
    {
        const char *before, *after;
        unsigned code; /* Told, or 0. */
        const char *at;
    } cases[] = {
        {"\\command(x){\n", "return 'Said' }\n\\paginate(a){\\x.}\n", 3435, "{\\x"},
        {"\\command(x){\n", "return 'Said' }\n\\paginate(a){Nothing said.}\n", 0, NULL},
        {"\\lua{\n", "}\n\\command(x){ return 'Said' }\n\\paginate(a){\\x.}\n", 3444, NULL},
    };

    for (size_t i = 0; i < 2 * sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const bool fits = i % 2;
        const size_t lines = (fits ? 90000 : 110000) / (sizeof(lua) - 1);
        const size_t size = lines * (sizeof(lua) - 1) + 256;
        char *source = malloc(size);
        CHECK(source);
        size_t length = (size_t)snprintf(source, size, "%s", cases[i / 2].before);
        for (size_t k = 0; k < lines; ++k)
        {
            memcpy(source + length, lua, sizeof(lua) - 1);
            length += sizeof(lua) - 1;
        }
        (void)snprintf(source + length, size - length, "%s", cases[i / 2].after);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request q = document_unlimited(document_request(&f));
        q.document.publishing = graph.result;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.outcome == LITRYN_DOCUMENT_EVALUATED);
        const unsigned code = fits ? 0 : cases[i / 2].code;
        CHECK(code ? call_in_error(&r,
                                   cases[i / 2].at
                                       ? (size_t)(strstr(source, cases[i / 2].at) + 1 - source)
                                       : 0,
                                   code, told)
                   : litryn_document_problem_count(r.result) == 0);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
        free(source);
    }
    puts("PASS Lua longer than a call may take is refused at its call, or at the helpers, and "
         "nowhere while nothing calls it");
    return true;
}

/* A call that failed, by an error of its Lua or at a limit, leaves nothing behind (SCRIPTING "Where
 * a call stands"): not what it made before that, nor its ids, nor what it changed in the helpers'
 * own values, which the next call finds as the setup left them. An allocation that fails in it is
 * none of the document's errors: the evaluation fails, whichever it is. */
static bool failed_calls_leave_nothing(void)
{
    static const char source[] =
        "\\lua{local n = 0 function count() n = n + 1 return n end}\n"
        "\\command(good){ return 'n' .. count() }\n"
        "\\command(bad, returns: blocks){ count() local made = doc.heading{level = 1, id = 'made', "
        "body = 'Made'} return doc.content{made, nil .. 'x'} }\n"
        "\\command(long, returns: blocks){ count() local made = doc.heading{level = 1, id = "
        "'made', "
        "body = 'Made'} while made do end return made }\n"
        "\\command(whole, returns: blocks){ return doc.heading{level = 1, id = 'made', "
        "body = 'n' .. count()} }\n"
        "\\paginate(a){\\good and \\good.\n\n\\bad\n\n\\long\n\n\\whole\n\n\\good \\ref(made, "
        "show: title).}\n";
    static const char *const texts[] = {"n1 and n1.", "\\bad", "\\long", "n1", "n1 n1."};
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    litryn_document_semantics *held = NULL;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL, &held) ==
              LITRYN_OK &&
          held);
    litryn_document_semantics_read(&request.document, held, NULL);
    test_allocator_state memory = {0};
    litryn_document_report report;
    CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_DOCUMENT_EVALUATED);
    CHECK(document_text(report.result, texts, 5) &&
          litryn_document_unknown_count(report.result) == 2);

    static const struct
    {
        const char *call;
        unsigned code;
    } told[] = {{"\\bad\n", 3199}, {"\\long\n", 3435}};

    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_semantic_issue issue = litryn_document_unknown(report.result, i);
        CHECK(litryn_semantic_issue_code(&issue) == told[i].code &&
              issue.origin.start == (size_t)(strstr(source, told[i].call) - source));
    }
    const size_t attempts = memory.attempts;
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    CHECK(attempts && !memory.live_count && !memory.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        memory = (test_allocator_state){.fail_on_attempt = fail};
        report = (litryn_document_report){0};
        CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !report.result && !memory.live_count && !memory.metadata_error);
    }
    litryn_document_semantics_release(held);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    printf("PASS a call that failed leaves nothing behind; %zu allocations failing each fail the "
           "evaluation\n",
           attempts);
    return true;
}

/* Before trust (LANGUAGE §9) no Lua runs, neither helpers nor a command's body: each call of a
 * Lua command shows as "Needs trust" and its source exactly, of the kind it declares, while the
 * native checks of its place and name stand as trusted. */
static bool needs_trust(void)
{
    static const char declarations[] = "\\lua{error('helpers never run')}\n"
                                       "\\command(big, returns: blocks){ error('never') }\n"
                                       "\\command(word, takes: inline){ error('never') }\n"
                                       "\\command(tag, inputs: (n: 1)){ error('never') }\n\n";

    static const struct
    {
        const char *text;
        const char *paragraphs[4];
        size_t count;
    } shown[] = {
        {"A \\tag(n: 2) here.", {"A Needs trust \\tag(n: 2) here."}, 1},
        {"Before.\n\n\\big\n\nAfter.", {"Before.", "Needs trust", "\\big", "After."}, 4},
        {"\\strong{\\tag} and \\tag().", {"Needs trust \\tag and Needs trust \\tag()."}, 1},
        {"A \\word{b\x01\xff"
         "c\xe2\x80\xa9"
         "d} here.",
         {"A Needs trust \\word{b\xef\xbf\xbd"
          "c\nd} here."},
         1},
    };

    for (size_t i = 0; i < sizeof(shown) / sizeof(shown[0]); ++i)
    {
        char source[512];
        CHECK(snprintf(source, sizeof(source), "%s%s", declarations, shown[i].text) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_request q = document_request(&f);
        q.untrusted = true;
        litryn_document_report r;
        CHECK(document_requested(&q, &r));
        CHECK(r.work.preparations == 0 && r.work.replays == 0 && r.work.callbacks == 0 &&
              r.work.instructions == 0);
        CHECK(litryn_document_call_count(r.result) == 0);
        CHECK(document_text(r.result, shown[i].paragraphs, shown[i].count));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    char source[512];
    {
        CHECK(snprintf(source, sizeof(source), "%sA \\big here.", declarations) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_request q = document_request(&f);
        q.untrusted = true;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(call_in_error(&r, strlen(declarations) + 2, 3301, "returns blocks") &&
              r.work.preparations == 0);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    /* Every allocation failure is clean: an operational error, nothing leaked. */
    CHECK(snprintf(source, sizeof(source), "%s%s", declarations, shown[1].text) > 0);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_document_request q = document_request(&f);
    q.untrusted = true;
    test_allocator_state state = {0};
    litryn_document_report r;
    CHECK(litryn_document_evaluate(test_allocator_make(&state), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_DOCUMENT_EVALUATED);
    /* A needs-trust stand-in is no problem's: the page marks none. */
    CHECK(litryn_document_stand_in_count(r.result) != 0 &&
          !litryn_document_problem_count(r.result));
    const size_t attempts = state.attempts;
    litryn_document_destroy(r.result);
    litryn_document_report_release(&r);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        CHECK(litryn_document_evaluate(test_allocator_make(&state), &q, &r) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              state.live_count == 0 && !state.metadata_error);
    }
    /* Refuse at each intermediate node, including the final sequence. No
     * unfinished handle can be used or handed to assembly. */
    for (size_t nodes = 1; nodes < 6; ++nodes)
    {
        state = (test_allocator_state){0};
        q.operation.content.nodes = nodes;
        CHECK(litryn_document_evaluate(test_allocator_make(&state), &q, &r) == LITRYN_OK);
        CHECK(r.outcome == LITRYN_DOCUMENT_LIMIT && r.limit == LITRYN_DOCUMENT_LIMIT_GRAPH &&
              !r.result && !r.work.preparations);
        litryn_document_report_release(&r);
        CHECK(!state.live_count && !state.metadata_error);
    }
    destroy(&f);
    puts("PASS untrusted: each Lua call shows as Needs trust and its source; nothing runs");
    return true;
}

/* A character that ends a line ends it, and each run of bytes that are not text is one U+FFFD, in
 * text evaluation makes as in text as written: what Lua makes, a value's text, what stands in for a
 * call. In a list's marker, one line, what ends a line is a space. */
static bool characters_of_made_text(void)
{
    static const struct
    {
        const char *text;
        const char *paragraphs[2];
        size_t count;
    } cases[] = {
        {"X \\made y",
         {"X a\nb\xef\xbf\xbd"
          "c\ny"},
         1},
        {"X \\zero y",
         {"X a\xef\xbf\xbd"
          "b y"},
         1},
        {"X \\ends y", {"X a\nb y"}, 1},
        {"X \\nosuch{a\x01\xff"
         "b\xe2\x80\xa9"
         "c} y",
         {"X \\nosuch{a\xef\xbf\xbd"
          "b\nc} y"},
         1},
        {"\\list(marker: \"-\\u{2028}+\"){\\item{A}}", {"- +", "A"}, 2},
    };

    static const char declared[] =
        "\\let(ends: \"a\\u{2029}b\")\n"
        "\\command(made){ return doc.text('a\\226\\128\\168b\\1\\127c\\194\\133') }\n"
        "\\command(zero){ return doc.text('a\\0b') }\n";
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char source[512];
        CHECK((size_t)snprintf(source, sizeof(source), "%s\\paginate(s){%s}\n", declared,
                               cases[i].text) < sizeof(source));
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, source, &graph, &r));
        CHECK(document_text(r.result, cases[i].paragraphs, cases[i].count));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS made text ends a line and marks what is no text as written text does");
    return true;
}

/* `\\space(kind)` is its fixed-width character, kept as text that never stretches; a bare `\\space`
 * stays the ordinary explicit space. */
static bool space_kinds(void)
{
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f,
                       "\\paginate(s){1\\space(thin)2\\space(hair)3\\space(em)4\\space(en)5\\space("
                       "digit)6\\space()7}\n",
                       &graph, &report));
    CHECK(report.result);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    static const char expected[] = "1\xe2\x80\x89"
                                   "2\xe2\x80\x8a"
                                   "3\xe2\x80\x83"
                                   "4\xe2\x80\x82"
                                   "5\xe2\x80\x87"
                                   "6 7";
    CHECK(view.utf8_length == sizeof(expected) - 1 &&
          text_reads(&view, 0, expected, sizeof(expected) - 1));
    size_t explicit_spaces = 0;
    for (size_t i = 0; i < view.item_count; ++i)
    {
        explicit_spaces += litryn_text_item_get(&view, i).kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE;
    }
    CHECK(explicit_spaces == 1); /* Only `\\space()`; the kinds are text. */
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS \\space(kind) is its fixed-width character; \\space() the explicit space");
    return true;
}

/* A refused option or value is located at itself with a sentence for its cause; a removed or
 * misspelled option name is simply one the command does not have. */
static bool located_refusals(void)
{
    static const struct
    {
        const char *text, *at, *says;
    } cases[] = {
        {"\\list(sort: numbered){\\item{A}}", "sort:", "no option of this name"},
        {"\\format(nosuch: 3pt){a}", "nosuch:", "no option of this name"},
        {"\\format(font-size: true){a}", "true", "does not take this value"},
        /* Paragraph and composition properties belong to \\block. */
        {"\\format(leading: 12pt){a}", "leading:", "no option of this name"},
        {"\\format(hyphenate: false){a}", "hyphenate:", "no option of this name"},
        {"\\link(3){x}", "3", "does not take this value"},
        {"\\heading(2){T}", "2", "does not take this value"},
        {"\\list(2){\\item{a}}", "2", "only a command's subject"},
        /* An address names its scheme, so a string target is never an id. */
        {"\\link(\"page.html\"){a}", "\"page.html\"", "out of range"},
        /* A colour with a comma missing while it is typed. */
        {"\\format(color: (r: 1, g: 2, b: 3 4)){a}", "(r:", "does not take this value"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].text, 0));
        const litryn_document_request q = document_request(&f);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        const size_t at = (size_t)(strstr(cases[i].text, cases[i].at) - cases[i].text);
        if (!problem_says(&r, at, cases[i].says))
            fprintf(stderr, "case %zu\n", i);
        CHECK(problem_says(&r, at, cases[i].says));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    puts("PASS a refused option or value is located at itself with its cause");
    return true;
}

/* A construct that misses a part, or is written wrong in another way, stands in alone (LANGUAGE
 * "Problems and their stand-ins"): what holds it is laid out as if it were text there, a list
 * round an item, a table round a row or a cell, a figure round its picture or caption, and a cell
 * so standing keeps the columns and rows it says it spans. A body left open closes where it is
 * recovered, and is no stand-in. */
static bool problems_stand_alone(void)
{
    static const struct
    {
        const char *text;
        const char *paragraphs[9];
        size_t count;
        bool open;
    } cases[] = {
        {"\\block{two \\strong(weight: ){x} three}", {"two \\strong(weight: ){x} three"}, 1, false},
        {"\\heading{Two \\strong(weight: ){x}}\n\nThree",
         {"Two \\strong(weight: ){x}", "Three"},
         2,
         false},
        {"\\list{\\item{a \\strong(weight: ){x}}\n\\item{b}}",
         {"\xe2\x80\xa2", "a \\strong(weight: ){x}", "\xe2\x80\xa2", "b"},
         4,
         false},
        {"One\\footnote{a \\strong(weight: ){x}} two",
         {"One1 two", "1", "a \\strong(weight: ){x}"},
         3,
         false},
        {"\\block{One \\strong{two\n\nthree}", {"One \\strong{two", "three"}, 2, false},
        {"One \\footnote(id: ){x} two", {"One \\footnote(id: ){x} two"}, 1, false},
        {"One \\page-number(numbering: ) two", {"One \\page-number(numbering: ) two"}, 1, false},
        {"One \\term(a: ){x} two", {"One \\term(a: ){x} two"}, 1, false},
        {"\\list{\\item(id: ){x}\n\\item{y}}", {"\\item(id: ){x}", "\xe2\x80\xa2", "y"}, 3, false},
        {"\\list{\\item{x}\n\\nosuch{y}\n\\item{z}}",
         {"\xe2\x80\xa2", "x", "\\nosuch{y}", "\xe2\x80\xa2", "z"},
         5,
         false},
        {"\\table{\\row(min-height: ){a | b}\n\\row{c | d}}",
         {"\\row(min-height: ){a | b}", "c", "d"},
         3,
         false},
        {"\\table{\\row(min-hight: 1in){\\cell(span: 2){x}}\n\\row{a | b}}",
         {"\\row(min-hight: 1in){\\cell(span: 2){x}}", "a", "b"},
         3,
         false},
        {"\\table{\\row{a | b}\n\\nosuch{x}\n\\row{c | d}}",
         {"a", "b", "\\nosuch{x}", "c", "d"},
         5,
         false},
        {"\\table{\\row{\\cell(span: ){x} | y}\n\\row{a | b}}",
         {"\\cell(span: ){x}", "y", "a", "b"},
         4,
         false},
        {"\\table{\\row{\\cell(spam: 2, span: 2){x}}\n\\row{a | b}}",
         {"\\cell(spam: 2, span: 2){x}", "a", "b"},
         3,
         false},
        {"\\table{\\row{\\cell(spam: 1, row-span: 2){x} | y}\n\\row{b}}",
         {"\\cell(spam: 1, row-span: 2){x}", "y", "b"},
         3,
         false},
        {"\\table{\\row(nosuch: 1){a}}", {"\\row(nosuch: 1){a}"}, 1, false},
        {"\\table{\\row{a | b}\n\\caption(id: ){T}}", {"a", "b", "\\caption(id: ){T}"}, 3, false},
        {"\\figure{\\rectangle(width: 1in, height: 1in)\n\\caption(id: ){C}}",
         {"", "\\caption(id: ){C}"},
         2,
         false},
        {"\\figure{\\rectangle(width: 1in, height: 1in)\n\\caption(style: nosuch){C}}",
         {"", "\\caption(style: nosuch){C}"},
         2,
         false},
        {"\\table{\\row{a | b}\n\\caption(style: nosuch){T}}",
         {"a", "b", "\\caption(style: nosuch){T}"},
         3,
         false},
        {"\\figure{\\image(\"a.png\", width: )\n\\caption{C}}",
         {"\\image(\"a.png\", width: )", "Figure 1. C"},
         2,
         false},
        /* A use of an artwork without an input it requires. */
        {"One \\patch two", {"One \\patch two"}, 1, false},
        {"One \\strong{a \\patch() b} two", {"One a \\patch() b two"}, 1, false},
        /* Bodies the end of the source closes. */
        {"One\n\n\\block{two", {"One", "two"}, 2, true},
        {"One\n\n\\quote{two", {"One", "two"}, 2, true},
        {"One\n\n\\list{\\item{two", {"One", "\xe2\x80\xa2", "two"}, 3, true},
        {"One\n\n\\table{\\row{\\cell{two", {"One", "two"}, 2, true},
        {"One\n\n\\verbatim{two", {"One", "two"}, 2, true},
        {"One \\verb{two", {"One two"}, 1, true},
        {"One\\footnote{two", {"One1", "1", "two"}, 3, true},
        {"One \\term{two", {"One two"}, 1, true},
        {"One\n\n\\boxed{two", {"One", "two"}, 2, true},
    };

    static const char commands[] =
        "\\command(term, takes: inline){ return doc.strong({body = doc.forward(body)}) }\n"
        "\\command(boxed, takes: blocks, returns: blocks){ return body }\n"
        "\\artwork(patch, inputs: (size: length)){\\rectangle(x: 0mm, y: 0mm, width: size, height: "
        "4mm)}\n";
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[1024];
        CHECK((size_t)snprintf(source, sizeof(source), "%s\\paginate(s){%s%s", commands,
                               cases[i].text, cases[i].open ? "" : "}\n") < sizeof(source));
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, source, &graph, &r));
        CHECK(r.result);
        CHECK(document_text(r.result, cases[i].paragraphs, cases[i].count));
        CHECK(litryn_document_problem_count(r.result) == (cases[i].open ? 0 : 1));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS a problem stands in alone in a list, a table, a figure or a note, and a body left "
         "open closes");
    return true;
}

/* What is wrong in the document's settings is left out alone, for the text of a block in a block
 * too: an option given twice, without its value, of no known name or none, or a second \\document.
 */
static bool settings_stand_in(void)
{
    static const char *const settings[] = {
        "\\document(tracking: 0.03em, tracking: -0.02em)", "\\document(tracking: )",
        "\\document(nosuch: 1)", "\\document(0.03em)",
        "\\document(font-size: 12pt)\n\\document(font-size: 11pt)"};
    static const char *const paragraphs[] = {"One", "two", "three"};
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i)
    {
        char source[256];
        CHECK((size_t)snprintf(source, sizeof(source),
                               "%s\n\\paginate(s){One\n\n\\block(align: left){two\n\n"
                               "\\block(align: right){three}}}\n",
                               settings[i]) < sizeof(source));
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, source, &graph, &r));
        CHECK(r.result);
        CHECK(document_text(r.result, paragraphs, 3));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS what is wrong in the document's settings leaves the text of every block");
    return true;
}

#define OBJECT "\xef\xbf\xbc"

/* A heading is one paragraph. What ends that before the heading does, wherever it is in it, stands
 * as its bytes, marked where it is written, and the rest of the heading and of the text is set. */
static bool headings_keep_one_paragraph(void)
{
    static const struct
    {
        const char *text; /* `~` before an evaluation error, ! before a block-site error. */
        const char *paragraphs[4];
        size_t count, stand_ins;
    } cases[] = {
        {"\\heading{A ~\\e \\emph{c}}", {"A \\e c"}, 1, 1},
        {"\\heading{~\\e \\strong(weight: ){b}}", {"\\e \\strong(weight: ){b}"}, 1, 2},
        {"\\heading{A !\\blankline() \\strong(weight: ){b}}",
         {"A \\blankline() \\strong(weight: ){b}"},
         1,
         2},
        {"\\list{\\item{\\heading{A ~\\e \\nosuch{b}}}}",
         {"\xe2\x80\xa2", "A \\e \\nosuch{b}"},
         2,
         2},
        {"\\heading{A ~\\parted b}", {"A \\parted b"}, 1, 1},
        {"~\\made", {"\\made"}, 1, 1},
        {"\\titled{One\n\n~two}", {"\\titled{One", "two}"}, 2, 1},
        /* An object beside its line ends no line, first in its heading too; a space after it there
         * is at the heading's start. */
        {"\\heading{\\ellipse(anchor: outside, width: 5mm, height: 5mm) A}", {OBJECT "A"}, 1, 0},
        {"\\heading{\\emph{\\ellipse(anchor: free, width: 5mm, height: 5mm)}}", {OBJECT}, 1, 0},
        {"\\heading{A \\ellipse(anchor: inside, width: 5mm, height: 5mm)}", {"A " OBJECT}, 1, 0},
    };

    static const char declared[] =
        "\\let(e: \"x\\n\\ny\")\n"
        "\\command(parted){ return doc.text('x\\n\\ny') }\n"
        "\\command(made, returns: blocks){ return doc.heading{level = 1, body = 'x\\n\\ny'} }\n"
        "\\command(titled, takes: blocks, returns: blocks){\n"
        "return doc.heading{level = 1, body = doc.forward(body)} }\n";
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char source[1024];
        CHECK((size_t)snprintf(source, sizeof(source), "%s\\paginate(s){Before.\n\n%s\n\nAfter.}\n",
                               declared, cases[i].text) < sizeof(source));
        char *mark = strpbrk(source, "~!");
        const bool block = mark && *mark == '!';
        CHECK(!mark == !cases[i].stand_ins);
        if (mark)
        {
            memmove(mark, mark + 1, strlen(mark));
        }
        const char *paragraphs[6] = {"Before."};
        memcpy(paragraphs + 1, cases[i].paragraphs, cases[i].count * sizeof(*paragraphs));
        paragraphs[cases[i].count + 1] = "After.";
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, source, &graph, &r));
        if (mark)
        {
            const size_t at = (size_t)(mark - source);
            CHECK(block ? misplaced_calls(&f, at, 1)
                        : problem_says(&r, at, "does not belong here"));
        }
        CHECK(document_text(r.result, paragraphs, cases[i].count + 2));
        CHECK(litryn_document_problem_count(r.result) == cases[i].stand_ins);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS what ends a heading's paragraph stands in alone, the heading and the text stay");
    return true;
}

/* So does one in a text that is an option's value, a header's or a footer's: the option stays as
 * it is written round it. */
static bool problems_stand_alone_in_options(void)
{
    static const char source[] =
        "\\document(footer: {Foot \\format(font-weight: red){y} of it})\n"
        "\\paginate(s, header: {Head \\color(nocolour){x} there}){Words.}\n";
    static const char *const texts[] = {"Words.", "Head \\color(nocolour){x} there",
                                        "Foot \\format(font-weight: red){y} of it"};
    fixture f;
    litryn_publishing_report graph = {0};
    CHECK(create(&f, source, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.story_count == 3);
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_document_request q = document_request(&f);
        q.document.publishing = graph.result;
        q.document.story = i;
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK && r.result);
        CHECK(document_text(r.result, &texts[i], 1));
        CHECK(litryn_document_problem_count(r.result) == (i ? 1 : 0));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
    }
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a problem stands in alone in a header's and a footer's text");
    return true;
}

/* A `features` or `stylistic-sets` list is the entries it keeps: one the graph left out for its
 * problem is as if it was not written. */
static bool features_left_out(void)
{
    static const char *const sources[] = {
        "\\style(s, features: [house.rust, \"zero\", \"case\"])\n\\paginate(t){\\block(s){x}}\n",
        "\\style(s, features: [\"zero\", house.rust, \"case\"])\n\\paginate(t){\\block(s){x}}\n",
        "\\style(s, features: [\"zero\", \"case\", house.rust])\n\\paginate(t){\\block(s){x}}\n",
        "\\style(s, stylistic-sets: [house.rust, 3])\n\\paginate(t){\\block(s){x}}\n"};
    for (size_t i = 0; i < sizeof(sources) / sizeof(*sources); ++i)
    {
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, sources[i], &graph, &r) && r.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.problem_count == 1);
        litryn_text_itemization_view v;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(r.result)), &v) ==
                  LITRYN_OK &&
              v.item_count);
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(v.typography, litryn_text_item_get(&v, 0).context,
                                            &c) == LITRYN_OK);
        const char *list = "";
        CHECK(litryn_typography_get_text(v.typography, c.values->features, &list) == LITRYN_OK);
        CHECK(i < 3 ? c.values->features.length == 10 && !memcmp(list, "+case+zero", 10)
                    : c.values->features_on >> LITRYN_TYPOGRAPHY_FEATURE_SS01 == 4);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS a list of features or of stylistic sets is the entries it keeps");
    return true;
}

/* What is wrong in an option is one problem, at its place, and the text is set without the option:
 * one outside the text whose value is read whole, a part of it wrong (a colour's `r`, a family of a
 * list); one of which the graph left out an entry, whose problem is the graph's alone; and a
 * composing option of a group in the text, the group then read as if it had none. */
static bool options_left_out(void)
{
    static const struct
    {
        const char *source, *at[4];
    } cases[] = {
        {"\\document(color: (r: nosuch, g: 20, b: 30))\n\\paginate(t){x}\n", {"nosuch"}},
        {"\\document(font-family: [1in, \"Tinos\"])\n\\paginate(t){x}\n", {"1in"}},
        {"\\style(s, text-stroke: (paint: nosuch))\n\\paginate(t, text-style: s){x}\n", {"nosuch"}},
        {"\\style(b, color: (r: nosuch, g: 1, b: 1))\n\\style(s, base: b)\n"
         "\\paginate(t, text-style: s){x}\n",
         {"nosuch"}},
        {"\\style(s, stylistic-sets: [house.rust, 1])\n\\paginate(t, text-style: s){x}\n",
         {"house.rust"}},
        {"\\style(s, features: [1in, \"liga\"], color: (r: 300, g: 1, b: 1), font-size: red)\n"
         "\\paginate(t, text-style: s){x}\n",
         {"1in", "\"liga\"", "300", "red"}},
        {"\\paginate(t){x\n\n\\group(anchor: above, shadow: (paint: nosuch))"
         "{\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in)}}\n",
         {"nosuch"}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, cases[i].source, &graph, &r) && r.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        const size_t found = litryn_document_unknown_count(r.result);
        size_t wanted = 0;
        for (; wanted < 4 && cases[i].at[wanted]; ++wanted)
        {
            const size_t at =
                (size_t)(strstr(cases[i].source, cases[i].at[wanted]) - cases[i].source);
            size_t told = 0;
            for (size_t k = 0; k < view.problem_count + found; ++k)
            {
                told += (k < found ? litryn_document_unknown(r.result, k).origin
                                   : view.problems[k - found].origin)
                            .start == at;
            }
            CHECK(told == 1);
        }
        CHECK(view.problem_count + found == wanted &&
              litryn_document_stand_in_count(r.result) == 0);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS an option in error is one problem at what is wrong, and the text is set without it");
    return true;
}

/* What an option in error, or a part, leaves without what it needs is left out with it, the one
 * problem, and the rest stands: an object of the page, and of the declaration that names one its
 * option alone, the others keeping their names. `at` is where the problem is told, `left` what is
 * left out. */
static bool objects_left_out(void)
{
    static const struct
    {
        const char *source, *at, *left;
    } cases[] = {
        {"\\artwork(art, inputs: (size: length)){\\rectangle(x: 0in, y: 0in, width: size, "
         "height: 1in)}\n\\page(p){\\art(x: 0in, y: 0in)}\n",
         "\\art(x: 0in, y: 0in)", "\\art(x: 0in, y: 0in)"},
        {"\\page(p){\\group(width: 2in){\\rectangle(width: 1in, height: 1in, x: 0in, y: 0in)}}\n",
         "\\group(", "\\group(width: 2in){\\rectangle(width: 1in, height: 1in, x: 0in, y: 0in)}"},
        {"\\page(p){\\path(fill: black){\\to(y: 1in)}}\n", "\\to(y: 1in)",
         "\\path(fill: black){\\to(y: 1in)}"},
        {"\\page(p){\\group(clip: \\path{\\to(y: 1in)}){\\rectangle(x: 0in, y: 0in, width: 1in, "
         "height: 1in)}}\n",
         "\\to(y: 1in)", "clip: \\path{\\to(y: 1in)}"},
        {"\\let(own: \\path{\\to(y: 1in)}, side: 2in)\n"
         "\\page(p){\\rectangle(x: 0in, y: 0in, width: side, height: side)}\n",
         "\\to(y: 1in)", "own: \\path{\\to(y: 1in)}"},
        {"\\let(own: \\rectangle(width: 2, height: 1in), side: 2in)\n"
         "\\page(p){\\rectangle(x: 0in, y: 0in, width: side, height: side)}\n",
         "2,", "own: \\rectangle(width: 2, height: 1in)"},
        {"\\page(p, header: {Head \\image(\"nosuch.png\", width: 4mm) of it}){}\n",
         "\\image(\"nosuch.png\", width: 4mm)", "\\image(\"nosuch.png\", width: 4mm)"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char source[512];
        CHECK((size_t)snprintf(source, sizeof(source), "%s\\paginate(t){x}\n", cases[i].source) <
              sizeof(source));
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, source, &graph, &r) && r.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        CHECK(view.problem_count == 1 && litryn_document_unknown_count(r.result) == 0);
        CHECK(view.problems[0].origin.start == (size_t)(strstr(source, cases[i].at) - source));
        CHECK(view.problems[0].left_out.start == (size_t)(strstr(source, cases[i].left) - source) &&
              view.problems[0].left_out.length == strlen(cases[i].left));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts(
        "PASS an object without what it needs is left out alone, one problem, and the rest stands");
    return true;
}

/* What is refused with something of it not written yet is syntax's problem, which names it there:
 * the graph and the text tell nothing more of it, and the rest stands. `at` is another mistake
 * beside it, a problem of its own. */
static bool unfinished_left_out(void)
{
    static const struct
    {
        const char *source, *at;
    } cases[] = {
        {"\\paginate(t){x}\n\\page(p){\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, "
         "fill: (r: , g: 0, b: 0))}\n",
         NULL},
        {"\\paginate(t){x}\n\\page(p){\\rectangle(x: 1in, y: 1in, width: , height: 1in)}\n", NULL},
        {"\\paginate(t){x}\n\\page(p){\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, "
         "fill: (r: , g: 0, b: 0), stroke: nosuch)}\n",
         "nosuch"},
        {"\\paginate(t){x}\n\\page(p){\\frame(", NULL},
        {"\\paginate(t, nosuch: 3){\\block(style: ", "nosuch"},
        {"\\style(s, corner: (top-left: ))\n\\paginate(t){\\block(s){x}}\n", NULL},
        {"\\style(s, word-spacing: (min: ))\n\\paginate(t){\\block(s){x}}\n", NULL},
        {"\\style(s, color: (r: , g: 20, b: 30))\n\\paginate(t){\\block(s){x}}\n", NULL},
        {"\\let(a: \\tint(, amount: 15%))\n\\paginate(t){x}\n", NULL},
        {"\\paginate(t){\\block(style: ){x}}\n", NULL},
        {"\\paginate(t){\\color(r: 9, g: , b: 7){x}}\n", NULL},
        {"\\paginate(t){\\figure{\\rectangle(width: 1in, height: 1in)"
         "\\caption(label-separator: ){c}}}\n",
         NULL},
        {"\\artwork(a, inputs: (tone: , size: 1in)){\\rectangle(width: size, height: 1in)}\n"
         "\\paginate(t){x}\n\\page(p){\\a(x: 1in, y: 1in, size: )}\n",
         NULL},
        {"\\let(a: (r: 1, g: , b: 3))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: (r: 1, g: 2, b: 3 4))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: (spot: , fallback: (c: 0%, m: 9%, y: 0%, k: 0%)))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: (spot: \"X\", fallback: ))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: \\tint(black, amount: ))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: \\tint(r: 1, g: , b: 3, amount: 20%))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: \\linear-gradient([black, , white]))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: \\linear-gradient([black, white], angle: ))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: \\linear-gradient([(at: , paint: black), (at: 9%, paint: white)]))\n"
         "\\paginate(t){x}\n",
         NULL},
        {"\\let(a: (paint: black, width: ))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: (paint: , width: 1pt))\n\\paginate(t){x}\n", NULL},
        {"\\let(a: (paint: black, dash: [1pt, , 2pt]))\n\\paginate(t){x}\n", NULL},
        {"\\style(s, stroke: (paint: , width: 1pt))\n\\paginate(t){\\block(s){x}}\n", NULL},
        /* A number's point with no digit after it yet reads as not written. */
        {"\\page(p){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, stroke: (width: 1.))}\n"
         "\\paginate(t){x}\n",
         NULL},
        {"\\page(p){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, "
         "fill: (r: 1., g: 2, b: 3))}\n\\paginate(t){x}\n",
         NULL},
        {"\\style(s, glyph-scaling: (min: 99.))\n\\paginate(t){\\block(s){x}}\n", NULL},
        {"\\style(s, font-size: 9pt., color: black)\n\\paginate(t){\\block(s){x}}\n", NULL},
        {"\\let(a: 8in., b: 2in)\n\\page(p, width: b){}\n\\paginate(t){x}\n", NULL},
        {"\\paginate(t){\\color((r: 1.)){x}}\n", NULL},
        /* Text is where none may stand, its braces closed or not. */
        {"\\paginate(t){x}\nBroken {\n\\page(p){}\n", "Broken"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        litryn_publishing_report graph = {0};
        litryn_document_report r;
        CHECK(story_report(&f, cases[i].source, &graph, &r) && r.result);
        litryn_publishing_view view;
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
        CHECK(litryn_semantic_issue_count(litryn_publishing_semantics(graph.result)) == 0);
        const size_t found = litryn_document_unknown_count(r.result);
        size_t told = 0;
        for (size_t k = 0; k < view.problem_count + found; ++k)
        {
            if (k >= found && view.problems[k - found].hint == LITRYN_PUBLISHING_HINT_NONE)
            {
                continue; /* Syntax's. */
            }
            const litryn_authored_origin at = k < found
                                                  ? litryn_document_unknown(r.result, k).origin
                                                  : view.problems[k - found].origin;
            CHECK(cases[i].at &&
                  at.start == (size_t)(strstr(cases[i].source, cases[i].at) - cases[i].source));
            ++told;
        }
        CHECK(told == (cases[i].at ? 1u : 0u));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS what is not written yet is syntax's problem alone, and the rest stands");
    return true;
}

/* Tables (LANGUAGE §8): each problem located at what is wrong, with its cause, the table standing
 * as its bytes where its text holds it; the options of a later table slice are problems where
 * written; a table with every kind of cell resolves, its cells
 * carrying their row, written cell and ordinal, `fr` read only from column-widths. */
static bool table_refusals(void)
{
    static const struct
    {
        const char *text, *at, *says;
    } cases[] = {
        /* Rows with different column counts, spans counted: at the row that differs (3423). */
        {"\\table{\\row{a | b}\n\\row{c | d | e}}", "\\row{c", "another number of columns"},
        {"\\table{\\row{\\cell(span: 2){a}}\n\\row{c | d | e}}", "\\row{c",
         "another number of columns"},
        /* One width a column; `fr` is a unit only there. */
        {"\\table(column-widths: [1fr]){\\row{a | b}}", "[1fr]", "out of range"},
        {"\\table(width: 1fr){\\row{a}}", "1fr", "out of range"},
        {"\\table(width: 150%){\\row{a}}", "150%", "does not take this value"},
        {"\\table(header-rows: 2){\\row{a}}", "2)", "out of range"},
        {"\\table(align: justify){\\row{a}}", "justify", "out of range"},
        {"\\table{\\row{\\cell(vertical-align: middle){a}}}", "middle", "out of range"},
        {"\\table{\\row{\\cell(span: 0){a}}}", "0)", "out of range"},
        /* An alternate fill is a fill. */
        {"\\table(alternate-fill: 3pt){\\row{a}}", "3pt", "does not take this value"},
        /* A span is all of the columns or 2 or more of them. */
        {"\\table(span: 1){\\row{a}}", "1)", "out of range"},
        {"\\table(span: 4294967295){\\row{a}}", "4294967295)", "out of range"},
        {"\\table(span: some){\\row{a}}", "some", "out of range"},
        /* Not yet set: refused where written. */
        {"\\table(anchor: top){\\row{a}}", "top", "this anchor does not place this object"},
        /* Rows spanned: within the table and its header, body or footer rows; a row's cells
         * beside those spanning into it. */
        {"\\table{\\row{\\cell(row-span: 2){a}}}", "2)", "out of range"},
        {"\\table(header-rows: 1){\\row{\\cell(row-span: 2){a} | b}\n\\row{c}}", "2)",
         "out of range"},
        {"\\table{\\row{\\cell(row-span: 2){a} | b}\n\\row{c | d}}", "\\row{c",
         "another number of columns"},
        {"\\table{\\row{\\cell(row-span: 0){a}}}", "0)", "out of range"},
        /* A cell turns by 0, 90, 180 or 270 degrees, counter-clockwise. */
        {"\\table{\\row{\\cell(rotation: 45deg){a}}}", "45deg", "out of range"},
        {"\\table{\\row{\\cell(rotation: 360deg){a}}}", "360deg", "out of range"},
        {"\\table{\\row{\\cell(rotation: -180deg){a}}}", "-180deg", "out of range"},
        {"\\table{\\row{\\cell(rotation: 180.5deg){a}}}", "180.5deg", "out of range"},
        {"\\table{\\row{\\cell(rotation: \"up\"){a}}}", "\"up\"", "does not take this value"},
        {"\\table{\\row(nosuch: 1){a}}", "nosuch:", "no option of this name"},
        /* A written cell is its part's whole content; a table holds rows and one caption. */
        {"\\table{\\row{x \\cell{a} | b}}", "\\cell{a}", "does not belong here"},
        {"\\table{\\row{a}\n\\caption{One}\n\\row{b}}", "\\row{b}", "does not belong here"},
        {"\\table{Text}", "Text", "does not belong here"},
        {"\\table{\\caption{One}Text}", "Text", "does not belong here"},
        {"\\table{\\caption{One}}", "\\table", "does not belong here"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char text[512];
        CHECK((size_t)snprintf(text, sizeof(text), "\\paginate(s){Before.\n\n%s\n\nAfter.}\n",
                               cases[i].text) < sizeof(text));
        fixture f;
        litryn_publishing_report graph;
        litryn_document_report r;
        CHECK(story_report(&f, text, &graph, &r));
        const char *found = strstr(strstr(text, cases[i].text), cases[i].at);
        CHECK(found);
        /* Standing as its bytes, the table's problem is listed with its code's wording. */
        if (!problem_says(&r, (size_t)(found - text), cases[i].says))
            fprintf(stderr, "table case %zu\n", i);
        CHECK(problem_says(&r, (size_t)(found - text), cases[i].says));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS a table's problems are located at what is wrong, with its cause");
    return true;
}

/* The paragraph box (LANGUAGE §6): a style, a `for:` style or a \block's own options set each
 * of its properties, the block's own first, then its style, then its `for:` styles; it never
 * inherits, but a block's box is drawn around every paragraph inside it, so its scopes share it.
 * The document style sets none. */
static bool paragraph_boxes(void)
{
    static const char text[] =
        "\\let(sand:(r:222,g:203,b:164),rust:(r:180,g:80,b:40))\n"
        "\\style(callout,fill:sand,inset:3mm,corner:2mm,stroke:(paint:rust,width:0.5pt))\n"
        "\\style(for:\\heading,stroke:(bottom:rust),inset:(bottom:2pt))\n"
        "\\style(boxy,font-size:11pt,fill:rust,inset:1in)\n"
        "\\document(style:boxy)\n"
        "\\paginate(s){Before.\n"
        "\n"
        "\\block(callout){Inside one.\n"
        "\n"
        "Inside two.\n"
        "\n"
        "\\list{\\item{Listed.}}}\n"
        "\n"
        "\\block(callout,fill:none,box-width:text){Own over style.}\n"
        "\n"
        "\\heading{Ruled}\n"
        "\n"
        "\\block(fill:rust,box-width:40mm,inset:(left:1pt)){Own.}\n"
        "\n"
        "After.}\n";
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    CHECK(story_report(&f, text, &graph, &report));
    if (!report.result)
        fprintf(stderr, "paragraph boxes: document=%u typography=%u\n", report.outcome,
                report.realization.typography_outcome);
    CHECK(report.result);
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    /* Each paragraph's box, in order: none, the callout block's (its list too), the second
     * block's, the heading's, the last block's, none. */
    const litryn_paragraph_box *boxes[8] = {0};
    const litryn_paragraph_box *last = NULL;
    size_t distinct = 0;
    CHECK(view.paragraph_count >= 7);
    CHECK(!litryn_text_paragraph_of(&view, 0)->paragraph_defaults->box &&
          !litryn_text_paragraph_of(&view, view.paragraph_count - 1)->paragraph_defaults->box);
    for (size_t p = 0; p < view.paragraph_count; ++p)
    {
        /* A list's generated marker is no scope of its own: layout hangs it in its item's box. */
        if (litryn_text_paragraph_of(&view, p)->list_marker)
            continue;
        const litryn_paragraph_box *box =
            litryn_text_paragraph_of(&view, p)->paragraph_defaults->box;
        if (box && box != last)
        {
            CHECK(distinct < 8);
            boxes[distinct++] = box;
        }
        last = box;
    }
    CHECK(distinct == 4);
    const litryn_paragraph_box *callout = boxes[0];
    const litryn_paragraph_box *own = boxes[1];
    const litryn_paragraph_box *ruled = boxes[2];
    const litryn_paragraph_box *plain = boxes[3];
    CHECK(callout && own && ruled && plain);
    /* The style's: a sand fill, a rust half-point stroke, 3mm insets, 2mm corners, the column. */
    CHECK(callout->paint.paints == 3u && callout->paint.rgb[0] == 222 &&
          callout->paint.stroke_rgb[0] == 180 &&
          callout->paint.lengths[4].absolute.denominator == 144 && !callout->edged &&
          callout->inset[0].absolute.numerator == 15 &&
          callout->inset[0].absolute.denominator == 127 &&
          callout->inset[3].absolute.numerator == 15 &&
          callout->parts.corner.corner.radius[2].absolute.denominator == 127 &&
          !callout->width_kind);
    /* Its own options before its style's, property by property. */
    CHECK(own->paint.paints == 2u && own->inset[1].absolute.numerator == 15 &&
          own->width_kind == 1 && !litryn_paragraph_box_equal(own, callout));
    /* A `for: \heading` style: a rule below, by edge, two points below its text. */
    CHECK(ruled->edged && ruled->edges.written == 4u && ruled->edges.edge[2].line.painted &&
          ruled->edges.edge[2].line.rgb == 0xb45028u && ruled->paint.paints == 2u &&
          ruled->inset[2].absolute.numerator == 1 && ruled->inset[2].absolute.denominator == 36 &&
          !ruled->inset[0].absolute.numerator);
    /* A fill insets 4pt each side its record leaves out. */
    CHECK(plain->paint.paints == 1u && plain->width_kind == 2 &&
          plain->width.absolute.numerator == 200 && plain->width.absolute.denominator == 127 &&
          plain->inset[3].absolute.denominator == 72 && plain->inset[1].absolute.numerator == 1 &&
          plain->inset[1].absolute.denominator == 18);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* Two blocks of one style have the same box, so the paragraphs share one. */
    static const char twice[] = "\\style(callout,fill:black,inset:(top:2pt))\n"
                                "\\paginate(s){\\block(callout){A}\n"
                                "\n"
                                "\\block(callout){B}\n"
                                "\n"
                                "\\block(fill:black,inset:(top:2pt,right:4pt)){C}}\n";
    CHECK(story_report(&f, twice, &graph, &report));
    CHECK(report.result);
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    CHECK(view.paragraph_count == 3);
    const litryn_paragraph_box *a = litryn_text_paragraph_of(&view, 0)->paragraph_defaults->box;
    const litryn_paragraph_box *b = litryn_text_paragraph_of(&view, 1)->paragraph_defaults->box;
    const litryn_paragraph_box *c = litryn_text_paragraph_of(&view, 2)->paragraph_defaults->box;
    /* Equal boxes are one record, whatever wrote them; another ink of one colour is another box. */
    CHECK(a && a == b && b == c && litryn_paragraph_box_equal(a, b));
    litryn_paragraph_box inked = *a;
    ++inked.paint.ink.value[0];
    CHECK(!litryn_paragraph_box_equal(a, &inked));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* Records named with \\let (LANGUAGE §3) read exactly as written in place: a style's and a
     * block's own corner, edges (each edge a \\let line) and insets, and a cell's, each box equal
     * to the one written out. */
    static const char named[] =
        "\\let(ink:(r:30,g:60,b:90),fine-rule:(paint:ink,width:0.5pt),soft:(top-left:6pt,"
        "bottom-right:3pt),ruled:(top:fine-rule,bottom:(paint:ink,width:2pt)),pad:(left:6pt,top:"
        "4pt))\n"
        "\\style(named,fill:ink,corner:soft,stroke:ruled,inset:pad)\n"
        "\\style(spelled,fill:ink,corner:(top-left:6pt,bottom-right:3pt),stroke:(top:"
        "(paint:ink,width:0.5pt),bottom:(paint:ink,width:2pt)),inset:(left:6pt,top:4pt))\n"
        "\\paginate(s){\\block(named){A}\n"
        "\n"
        "\\block(spelled){B}\n"
        "\n"
        "\\block(corner:soft,stroke:ruled){C}\n"
        "\n"
        "\\block(corner:(top-left:6pt,bottom-right:3pt),stroke:(top:fine-rule,bottom:(paint:ink,"
        "width:2pt))){D}}\n";
    CHECK(story_report(&f, named, &graph, &report));
    CHECK(report.result);
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(report.result)),
              &view) == LITRYN_OK);
    CHECK(view.paragraph_count == 4);
    const litryn_paragraph_box *named_box[4];
    for (size_t p = 0; p < 4; ++p)
    {
        named_box[p] = litryn_text_paragraph_of(&view, p)->paragraph_defaults->box;
        CHECK(named_box[p] && named_box[p]->edged &&
              named_box[p]->parts.corner.corner.radius[0].absolute.numerator);
    }
    CHECK(litryn_paragraph_box_equal(named_box[0], named_box[1]) &&
          named_box[0]->inset[3].absolute.numerator &&
          litryn_paragraph_box_equal(named_box[2], named_box[3]));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);

    /* Refusals, located at what is wrong. */
    static const struct
    {
        const char *text, *at, *says;
    } refused[] = {
        {"\\format(fill:black){a}", "fill:", "no option of this name"},
        {"\\block(fill:3pt){a}", "3pt", "does not take this value"},
        {"\\block(corner:-1pt){a}", "-1pt", "out of range"},
        {"\\block(inset:(middle:1pt)){a}", "middle:", "out of range"},
        {"\\block(box-width:wide){a}", "wide", "out of range"},
        {"\\block(box-width:0pt){a}", "0pt", "out of range"},
        {"\\block(stroke:(top:black,width:1pt)){a}", "width:", "out of range"},
        /* A box inside a box is not yet drawn. */
        {"\\block(fill:black){\\block(fill:white){a}}", "\\block(fill:white)", "does not belong"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(create(&f, refused[i].text, 0));
        const litryn_document_request q = document_request(&f);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        const size_t at = (size_t)(strstr(refused[i].text, refused[i].at) - refused[i].text);
        if (!problem_says(&r, at, refused[i].says))
            fprintf(stderr, "box case %zu\n", i);
        CHECK(problem_says(&r, at, refused[i].says));
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    puts("PASS the paragraph box: own options, style, for: styles; shared by equal boxes");
    return true;
}

static bool same_rational(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

static bool same_length_value(litryn_quantity_length a, litryn_quantity_length b)
{
    return same_rational(a.absolute, b.absolute) && same_rational(a.em, b.em);
}

/* Two stores' paragraph records alike: their style names equal by their bytes and their boxes by
 * their values (each store holds its own), every other field byte for byte. */
static bool same_block(const litryn_publishing_paragraph *x, const litryn_publishing_paragraph *y)
{
    litryn_publishing_paragraph block[2] = {*x, *y};
    const char *names[2][2] = {{x->drop_cap_style, y->drop_cap_style},
                               {x->first_line_style, y->first_line_style}};
    for (int n = 0; n < 2; ++n)
    {
        if (!names[n][0] != !names[n][1] || (names[n][0] && strcmp(names[n][0], names[n][1])))
        {
            return false;
        }
    }
    if (!x->box != !y->box || (x->box && !litryn_paragraph_box_equal(x->box, y->box)))
    {
        return false;
    }
    for (int k = 0; k < 2; ++k)
    {
        block[k].drop_cap_style = block[k].first_line_style = NULL;
        block[k].box = NULL;
    }
    return !memcmp(&block[0], &block[1], sizeof(block[0]));
}

/* Each shared record of a story's typography is held exactly by the contexts and text paragraphs
 * pointing at it, a box by the paragraph records that name it, each once: none is released while
 * pointed at (its place reused under its holders), and none is held by no one. */
static bool holders_exact(const litryn_typography_context *contexts, size_t count,
                          const litryn_text_itemization_view *text)
{
    const size_t records = 4 * count + 2 * text->paragraph_count;
    const void **all = calloc(records, sizeof(*all));
    CHECK(all != NULL);
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        all[n++] = contexts[i].properties;
        all[n++] = contexts[i].values;
        all[n++] = contexts[i].paragraph_defaults;
    }
    for (size_t i = 0; i < text->paragraph_count; ++i)
    {
        CHECK(litryn_text_paragraph_of(text, i)->paragraph_defaults != NULL);
        all[n++] = litryn_text_paragraph_of(text, i)->paragraph_defaults;
    }
    const size_t blocks = n;
    for (size_t i = 0; i < blocks; ++i)
    {
        const bool block = i >= 3 * count || i % 3 == 2;
        size_t before = 0;
        while (block && before < i && all[before] != all[i])
        {
            ++before;
        }
        if (block && before == i && all[i])
        {
            all[n++] = ((const litryn_publishing_paragraph *)all[i])->box;
        }
    }
    bool exact = true;
    for (size_t i = 0; i < n && exact; ++i)
    {
        if (all[i] == NULL || all[i] == &litryn_typography_no_paragraph)
        {
            continue;
        }
        size_t pointing = 0;
        for (size_t j = 0; j < n; ++j)
        {
            pointing += all[j] == all[i];
        }
        if (pointing != litryn_typography_store_holders(all[i]))
        {
            fprintf(stderr, "record %zu: %zu point at it, %zu hold it\n", i, pointing,
                    litryn_typography_store_holders(all[i]));
            exact = false;
        }
    }
    free(all);
    return exact;
}

/* The distinct shared records a store holds: provenance arrays, paragraph blocks and values. */
static void store_records(const litryn_typography_store *s, size_t *provenance, size_t *paragraphs,
                          size_t *values)
{
    *provenance = s ? s->records->properties.live : 0;
    *paragraphs = s ? s->records->paragraphs.live : 0;
    *values = s ? s->records->values.live : 0;
}

/* The contexts of a story's text, from its realization's store: each whole
 * (litryn_typography_get_context), the caller's to free. */
static litryn_typography_context *story_contexts(const litryn_document_result *r,
                                                 const litryn_typography_store **store,
                                                 size_t *count)
{
    litryn_text_itemization_view view;
    if (litryn_text_itemization_get(
            litryn_content_realization_items(litryn_document_realization(r)), &view) != LITRYN_OK)
    {
        return NULL;
    }
    *store = litryn_typography_store_of(view.typography);
    *count = litryn_typography_store_count(*store);
    litryn_typography_context *all = calloc(*count, sizeof(*all));
    for (size_t i = 0; all && i < *count; ++i)
    {
        if (litryn_typography_get_context(view.typography, i, &all[i]) != LITRYN_OK)
        {
            free(all);
            return NULL;
        }
    }
    return all;
}

/* Contexts share equal provenance arrays and paragraph blocks (litryn_typography_store, DEVELOPMENT
 * "No artificial limits"). The control that shares none must give every context the same record,
 * field for field (its own fields with the shared parts' pointers set aside, and the shared parts
 * by value), in text with every kind of context: nested lists, headings, inline styles, notes,
 * tables, boxes, and paragraphs with a first-line style and a drop cap, whose blocks name their own
 * twin and cap. And the records of N equal paragraphs do not grow with N. */
#define STYLED_SETUP \
    "\\style(basic, font-size: 11pt, leading: 1.3em, align: justify, start-indent: 1.5em, " \
    "space-before: 4pt, tab-stops: [18mm, 40mm], word-spacing: (min: 80%, desired: 90%, max: " \
    "133%))\n" \
    "\\style(quote, font-size: 0.9em, leading: 1.2em, start-indent: 2em, end-indent: 1.5em)\n" \
    "\\document(style: basic)\n"

static bool shared_contexts(void)
{
    static const char *const documents[] = {
        "\\paginate(s){a\n\nb\n\nc}\n",
        "\\style(smallcaps, caps: small, tracking: 0.04em)\n"
        "\\style(capital, color: (r: 150, g: 40, b: 30))\n"
        "\\style(opening, first-line-style: smallcaps)\n"
        "\\style(chapter, drop-cap: 2, drop-cap-style: capital, first-line-style: smallcaps)\n"
        "\\paginate(s){\\block(chapter){One \\emph{two} three.}\n\n"
        "\\block(opening){Four \\strong{five}.}\n\n\\block(chapter){Six seven.}\n\nEight.}\n",
        "\\style(for: \\list(level: 2), font-size: 11pt)\n"
        "\\paginate(s){\\heading{Title}\n\nText\\footnote{A note \\emph{here}.} and "
        "\\link(\"https://e.org\"){a link}.\n\n"
        "\\list{\\item{A\n\n\\list(kind: numbered){\\item{B}\\item{C \\emph{c}}}}\\item{D}}\n\n"
        "\\table{\\row{a | b}\n\\row{c | \\emph{d}}}\n\nAfter.}\n",
        "\\style(callout,fill:(r:222,g:203,b:164),inset:3mm)\n"
        "\\paginate(s){Before.\n\n\\block(callout){Inside one.\n\nInside \\format(font-size: 2em)"
        "{two}.}\n\n\\heading(level: 2){Ruled}\n\nAfter.}\n",
        /* Text paragraphs whose blocks differ from their context's: a paragraph going on after a
         * list written in it (no drop cap or first-line style), a caption written first (keeping
         * with its object) and a spanning figure's paragraphs. */
        "\\artwork(chart){\\rectangle(x: 0in, y: 0in, width: 2in, height: 0.75in, "
        "fill: (r: 40, g: 70, b: 120))}\n"
        "\\style(capital, color: (r: 150, g: 40, b: 30))\n"
        "\\style(chapter, drop-cap: 2, drop-cap-style: capital, first-line-style: capital)\n"
        "\\paginate(s){\\heading{Title}\n\n"
        "\\block(chapter){Before \\list{\\item{inner}} after the list.}\n\n"
        "\\figure(span: all){\\group(width: 2in, height: 0.75in){\\chart}\\caption{A chart.}}\n\n"
        "\\figure{\\caption{Caption first.}\\group(width: 2in, height: 0.75in){\\chart}}\n\n"
        "Tail.}\n",
        /* Paragraph properties resolved from em and percentages (leading, indents, tab stops,
         * spacing), so blocks hold computed rationals. */
        STYLED_SETUP "\\paginate(s){One.\n\n\\block(quote){Two \\emph{two}.}\n\nThree.\n\n"
                     "\\block(quote){Four.}}\n",
        ("\\style(callout, fill: black)\n\\paginate(s){\\block(callout){One \\emph{two}.}\n\n"
         "\\block(fill: black){Three.}\n\n\\block(fill: white){Four.}\n\nFive.}\n"),
    };
    for (size_t d = 0; d < sizeof(documents) / sizeof(*documents); ++d)
    {
        fixture f[2];
        litryn_publishing_report graph[2];
        litryn_document_report report[2];
        litryn_typography_context *contexts[2];
        const litryn_typography_store *store[2];
        size_t count[2];
        for (int distinct = 0; distinct < 2; ++distinct)
        {
            CHECK(create(&f[distinct], documents[d], 0));
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f[distinct].source,
                                                    source_id, f[distinct].authored, NULL, NULL,
                                                    &graph[distinct]) == LITRYN_OK &&
                  graph[distinct].result);
            litryn_document_request request = document_request(&f[distinct]);
            request.document.publishing = graph[distinct].result;
            request.document.story = 0;
            request.document.distinct_contexts = distinct;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &request,
                                           &report[distinct]) == LITRYN_OK &&
                  report[distinct].result);
            contexts[distinct] =
                story_contexts(report[distinct].result, &store[distinct], &count[distinct]);
            CHECK(contexts[distinct] != NULL);
        }
        CHECK(count[0] == count[1] && count[0] > 2);
        size_t records[2][3];
        for (int k = 0; k < 2; ++k)
        {
            store_records(store[k], &records[k][0], &records[k][1], &records[k][2]);
        }
        /* Distinct: one of each per context (and blocks for text paragraphs whose blocks differ
         * from their context's); shared: fewer. */
        CHECK(records[1][0] == count[1] && records[1][1] >= count[1] && records[1][2] == count[1]);
        CHECK(records[0][0] < count[0] && records[0][1] < count[0] && records[0][2] < count[0]);
        for (size_t i = 0; i < count[0]; ++i)
        {
            /* Each store holds its own names: equal by their bytes. */
            litryn_typography_context own[2];
            CHECK(!strcmp(contexts[0][i].paragraph_style, contexts[1][i].paragraph_style));
            for (int k = 0; k < 2; ++k)
            {
                memcpy(&own[k], &contexts[k][i], sizeof(own[k]));
                own[k].properties = NULL;
                own[k].paragraph_defaults = NULL;
                own[k].values = NULL;
                own[k].paragraph_style = NULL;
            }
            CHECK(!memcmp(&own[0], &own[1], sizeof(own[0])));
            CHECK(same_block(contexts[0][i].paragraph_defaults, contexts[1][i].paragraph_defaults));
            CHECK(!memcmp(contexts[0][i].values, contexts[1][i].values,
                          sizeof(litryn_typography_values)));
            CHECK(!memcmp(contexts[0][i].properties, contexts[1][i].properties,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT * sizeof(litryn_typography_provenance)));
        }
        litryn_text_itemization_view text[2];
        for (int k = 0; k < 2; ++k)
        {
            CHECK(litryn_text_itemization_get(litryn_content_realization_items(
                                                  litryn_document_realization(report[k].result)),
                                              &text[k]) == LITRYN_OK);
        }
        CHECK(text[0].paragraph_count == text[1].paragraph_count);
        for (int k = 0; k < 2; ++k)
        {
            CHECK(holders_exact(contexts[k], count[k], &text[k]));
        }
        for (size_t i = 0; i < text[0].paragraph_count; ++i)
        {
            CHECK(same_block(litryn_text_paragraph_of(&text[0], i)->paragraph_defaults,
                             litryn_text_paragraph_of(&text[1], i)->paragraph_defaults));
        }
        for (int k = 0; k < 2; ++k)
        {
            free(contexts[k]);
            litryn_document_destroy(report[k].result);
            litryn_publishing_report_destroy(&graph[k]);
            destroy(&f[k]);
        }
    }
    /* Plain paragraphs, and styled ones alternating with a block of em-resolved properties. */
    for (int styled = 0; styled < 2; ++styled)
    {
        size_t first[3] = {0};
        for (size_t n = 1; n <= 64; n *= 4)
        {
            char text[4096];
            size_t at = (size_t)snprintf(text, sizeof(text), "%s\\paginate(s){x",
                                         styled ? STYLED_SETUP : "");
            for (size_t i = 1; i < n; ++i)
            {
                at += (size_t)snprintf(text + at, sizeof(text) - at,
                                       styled && i % 2 ? "\n\n\\block(quote){x}" : "\n\nx");
            }
            (void)snprintf(text + at, sizeof(text) - at, "}\n");
            fixture f;
            litryn_publishing_report graph;
            litryn_document_report report;
            CHECK(story_report(&f, text, &graph, &report) && report.result);
            const litryn_typography_store *store = NULL;
            size_t count = 0, records[3];
            litryn_typography_context *all = story_contexts(report.result, &store, &count);
            CHECK(all != NULL);
            free(all);
            store_records(store, &records[0], &records[1], &records[2]);
            printf(
                "shared contexts styled=%d paragraphs=%zu contexts=%zu provenance=%zu blocks=%zu "
                "values=%zu\n",
                styled, n, count, records[0], records[1], records[2]);
            /* Blocks and values are fixed; provenance too, but for a `\\block` occurrence's own
             * (its two contexts' local routes name it as their owner). */
            CHECK(n < (styled ? 16u : 4u) ||
                  (records[0] == first[0] + (styled ? 2 * (n / 2 - n / 8) : 0) &&
                   records[1] == first[1] && records[2] == first[2]));
            first[0] = records[0];
            first[1] = records[1];
            first[2] = records[2];
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
        }
    }
    puts("PASS contexts share equal records, field for field as a context of its own");
    return true;
}

static bool same_table(const litryn_typography_table_place *a,
                       const litryn_typography_table_place *b)
{
    const litryn_table *x = a->table;
    const litryn_table *y = b->table;
    CHECK(x->columns == y->columns && x->header_rows == y->header_rows &&
          x->footer_rows == y->footer_rows && x->width_kind == y->width_kind &&
          x->align == y->align && x->span == y->span && same_length_value(x->width, y->width) &&
          same_rational(x->width_share, y->width_share) && x->row_rule == y->row_rule &&
          x->column_rule == y->column_rule && x->alternating == y->alternating &&
          litryn_paragraph_box_equal(&x->box, &y->box) &&
          litryn_paragraph_box_equal(&x->alternate, &y->alternate));
    const litryn_table_column *xw = a->columns;
    const litryn_table_column *yw = b->columns;
    CHECK(!xw == !yw && x->columns_written == !!xw);
    for (unsigned c = 0; xw && c < x->columns; ++c)
    {
        CHECK(xw[c].kind == yw[c].kind && same_length_value(xw[c].length, yw[c].length) &&
              same_rational(xw[c].share, yw[c].share));
    }
    for (unsigned c = 0; c < 4; ++c)
    {
        CHECK(same_length_value(x->cell_inset[c], y->cell_inset[c]));
    }
    for (unsigned c = 0; c < 2; ++c)
    {
        CHECK(x->rules[c].line.painted == y->rules[c].line.painted &&
              x->rules[c].line.rgb == y->rules[c].line.rgb &&
              same_length_value(x->rules[c].line.width, y->rules[c].line.width) &&
              x->rules[c].line.dash_count == y->rules[c].line.dash_count);
    }
    return true;
}

/* Two rows, two written cells, or the parts two rows' bare cells share; NULL twice for none. */
static bool same_table_part(const litryn_table_part *x, const litryn_table_part *y)
{
    CHECK(!x == !y);
    CHECK(!x || ((!x->cell || x->ordinal == y->ordinal) && x->cells == y->cells &&
                 x->covered == y->covered && x->cell == y->cell && x->header == y->header &&
                 x->footer == y->footer && x->inset == y->inset &&
                 x->vertical_align == y->vertical_align && x->row_span == y->row_span &&
                 x->turn == y->turn && same_length_value(x->min_height, y->min_height) &&
                 litryn_paragraph_box_equal(&x->box, &y->box)));
    return true;
}

/* A paragraph stands in the same table, row and cell in both texts, `before` where the ones before
 * them stand, their records alike. */
static bool same_table_place(const litryn_typography_table_place *a,
                             const litryn_typography_table_place *b,
                             const litryn_typography_table_place *a_before,
                             const litryn_typography_table_place *b_before)
{
    CHECK(!a->table == !b->table && !a->row == !b->row && !a->cell == !b->cell &&
          a->ordinal == b->ordinal);
    CHECK((a->table == a_before->table) == (b->table == b_before->table) &&
          (a->row == a_before->row) == (b->row == b_before->row) &&
          (a->cell == a_before->cell) == (b->cell == b_before->cell));
    CHECK(a->table == a_before->table || !a->table || same_table(a, b));
    CHECK(same_table_part(a->cell, b->cell));
    if (!a->row || a->row == a_before->row)
    {
        return true;
    }
    CHECK(same_table_part(a->row, b->row));
    CHECK(same_table_part(litryn_table_bare(&a->in, a->row), litryn_table_bare(&b->in, b->row)));
    const litryn_table_cell *xc = litryn_table_row_cells(&a->in, a->row);
    const litryn_table_cell *yc = litryn_table_row_cells(&b->in, b->row);
    for (unsigned c = 0; c < a->row->cells; ++c)
    {
        CHECK(xc[c].column == yc[c].column && xc[c].span == yc[c].span &&
              xc[c].row_span == yc[c].row_span && xc[c].empty == yc[c].empty);
    }
    return true;
}

typedef struct evaluated
{
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report report;
    litryn_document_semantics *semantics;
    litryn_text_itemization_view items;
} evaluated;

static bool evaluate_document(const char *source, evaluated *out)
{
    CHECK(create(&out->f, source, 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), out->f.source, source_id,
                                            out->f.authored, NULL, NULL,
                                            &out->graph) == LITRYN_OK &&
          out->graph.result);
    litryn_document_request request = document_request(&out->f);
    request.document.publishing = out->graph.result;
    request.baseline.code_family = "Code";
    /* Numbers and references across what calls generate, as the editor and the CLI read them. */
    out->semantics = NULL;
    if (litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL,
                                          &out->semantics) == LITRYN_OK &&
        out->semantics)
    {
        request.document.semantics = litryn_document_semantics_index(out->semantics);
    }
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &out->report) == LITRYN_OK);
    if (!out->report.result)
    {
        return true;
    }
    CHECK(litryn_text_itemization_get(
              litryn_content_realization_items(litryn_document_realization(out->report.result)),
              &out->items) == LITRYN_OK);
    return true;
}

static void release_document(evaluated *e)
{
    litryn_document_destroy(e->report.result);
    litryn_document_report_release(&e->report);
    if (e->semantics)
    {
        litryn_document_semantics_release(e->semantics);
    }
    litryn_publishing_report_destroy(&e->graph);
    destroy(&e->f);
}

/* The place of the first paragraph in the first table's row `k`, none past the last. */
static litryn_typography_table_place table_row(const evaluated *e, size_t k)
{
    const litryn_table *first = nth_table(&e->items, 0).table;
    for (size_t p = 0; p < e->items.paragraph_count; ++p)
    {
        const litryn_typography_table_place at = table_place(&e->items, p);
        if (at.row && at.table == first && row_number(&e->items, p) == k)
        {
            return at;
        }
    }
    return (litryn_typography_table_place){0};
}

/* Two evaluated documents, `x` a table written in source and `y` the same table built in Lua,
 * realize alike: the same paragraphs and text, each in the same table, row, cell and ordinal, and
 * the same table, row and cell records. */
static bool same_realized_tables(const evaluated *x, const evaluated *y, const char *label)
{
    if (!x->report.result || !y->report.result)
        fprintf(stderr, "%s: document %d and %d, typography %d and %d\n", label, x->report.outcome,
                y->report.outcome, x->report.realization.typography_outcome,
                y->report.realization.typography_outcome);
    CHECK(x->report.result && y->report.result);
    CHECK(x->items.paragraph_count == y->items.paragraph_count);
    litryn_typography_table_place a_before = {0};
    litryn_typography_table_place b_before = {0};
    for (size_t p = 0; p < x->items.paragraph_count; ++p)
    {
        const litryn_text_paragraph a_at = litryn_text_paragraph_get(&x->items, p);
        const litryn_text_paragraph b_at = litryn_text_paragraph_get(&y->items, p);
        const litryn_text_paragraph *a = &a_at, *b = &b_at;
        const litryn_typography_table_place at = table_place(&x->items, p);
        const litryn_typography_table_place bt = table_place(&y->items, p);
        if (a->logical_length != b->logical_length)
            fprintf(stderr, "%s paragraph %zu: %zu and %zu bytes\n", label, p, a->logical_length,
                    b->logical_length);
        litryn_text_cursor at_a = {0};
        litryn_text_cursor at_b = {0};
        CHECK(a->logical_length == b->logical_length &&
              litryn_text_sequence_bytes_same(x->items.chunks, &at_a, a->logical_start,
                                              y->items.chunks, &at_b, b->logical_start,
                                              a->logical_length));
        CHECK(same_table_place(&at, &bt, &a_before, &b_before) &&
              row_number(&x->items, p) == row_number(&y->items, p));
        a_before = at;
        b_before = bt;
    }
    CHECK(nth_table(&x->items, 0).table);
    return true;
}

/* A table built in Lua realizes as the table written in source (same_realized_tables). This runs
 * on both Lua engines; tests/test_generated_tables.c compares the PDFs. */
static bool generated_tables(void)
{
    static const char frame[] =
        "\\let(ink: (r: 32, g: 40, b: 52))\n"
        "\\let(hairline: (paint: ink, width: 0.5pt))\n"
        "\\let(sand: (r: 230, g: 220, b: 190))\n"
        "\\style(table-head, font-weight: 700, stroke: (top: ink, bottom: hairline))\n"
        "\\command(gen, takes: inline, returns: blocks){ return %s }\n"
        "\\paginate(s){Before.\n\n%s\n\nAfter.}\n";

    static const struct
    {
        const char *source, *lua;
    } pairs[] = {
        {"\\table(tides, column-widths: [16mm, 1fr, 1.5fr], header-rows: 1, header-style: "
         "table-head){\n\\row{Time | Height | Note}\n\\row(stroke: (bottom: ink)){\\cell(span: "
         "2){Calm} | 0.3 m}\n\\caption{Readings.}\n}",
         "doc.table{id = 'tides', column_widths = {16 * mm, doc.fr(1), doc.fr(1.5)}, header_rows "
         "= 1, header_style = 'table-head', body = {doc.row{body = {'Time', 'Height', 'Note'}}, "
         "doc.row{stroke = {bottom = 'ink'}, body = {doc.cell{span = 2, body = 'Calm'}, '0.3 "
         "m'}}, doc.caption{body = 'Readings.'}}}"},
        {"\\table{\n\\row{a | | c}\n\\row{ | e | }\n}",
         "doc.table{body = {doc.row{body = {'a', '', 'c'}}, doc.row{body = {'', 'e', ' '}}}}"},
        {"\\table(fill: sand, stroke: (top: (paint: ink, width: 2pt, dash: [3pt, 1pt]), bottom: "
         "none), cell-inset: (top: 3pt), alternate-fill: sand, row-rule: hairline, "
         "width: 80%){\n\\row{\\cell(row-span: 2, inset: 5pt, vertical-align: center, corner: "
         "(top-left: 1pt), fill: sand){a} | b}\n\\row(min-height: 20mm, fill: none){c}\n}",
         "doc.table{fill = 'sand', stroke = {top = {paint = 'ink', width = 2 * pt, dash = {3 * "
         "pt, 1 * pt}}, bottom = 'none'}, cell_inset = {top = 3 * pt}, "
         "alternate_fill = 'sand', row_rule = 'hairline', width = doc.percent(80), body = "
         "{doc.row{body = {doc.cell{row_span = 2, inset = 5 * pt, vertical_align = 'center', "
         "corner = {top_left = 1 * pt}, fill = 'sand', body = 'a'}, 'b'}}, doc.row{min_height = "
         "20 * mm, fill = 'none', body = {'c'}}}}"},
        {"\\table(column-widths: [12mm, 1fr]){\n\\row(min-height: 24mm){\\cell(rotation: "
         "90deg){North} | \\cell(rotation: 180deg){Up}}\n}",
         "doc.table{column_widths = {12 * mm, doc.fr(1)}, body = {doc.row{min_height = 24 * mm, "
         "body = {doc.cell{rotation = 90, body = 'North'}, doc.cell{rotation = 180, body = "
         "'Up'}}}}}"},
        {"\\table(fill: (r: 250, g: 245, b: 230), alternate-fill: (r: 230, g: 240, b: 250), "
         "stroke: (top: (r: 200, g: 0, b: 0), bottom: (paint: (r: 0, g: 90, b: 160), width: "
         "1.5pt)), row-rule: (paint: (r: 0, g: 128, b: 0), width: 0.5pt)){\n\\row{\\cell(fill: (r: "
         "255, g: 0, b: 255), stroke: (r: 0, g: 0, b: 0)){a} | b}\n\\row{c | d}\n\\row{e | f}\n}",
         "doc.table{fill = {r = 250, g = 245, b = 230}, alternate_fill = {r = 230, g = 240, b = "
         "250}, stroke = {top = {r = 200, g = 0, b = 0}, bottom = {paint = {r = 0, g = 90, b = "
         "160}, width = 1.5 * pt}}, row_rule = {paint = {r = 0, g = 128, b = 0}, width = 0.5 * "
         "pt}, body = {doc.row{body = {doc.cell{fill = {r = 255, g = 0, b = 255}, stroke = {r = 0, "
         "g = 0, b = 0}, body = 'a'}, 'b'}}, doc.row{body = {'c', 'd'}}, doc.row{body = {'e', "
         "'f'}}}}"},
        {"\\table{\n\\row{\\strong{bold} text | \\cell{typed}}\n}",
         "doc.table{body = {doc.row{body = {doc.content{doc.strong{body = 'bold'}, ' text'}, "
         "doc.cell{body = doc.forward(body)}}}}}"},
    };

    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        char source[4096], lua[4096];
        CHECK(snprintf(source, sizeof(source), frame, "doc.text('unused')", pairs[i].source) > 0);
        CHECK(snprintf(lua, sizeof(lua), frame, pairs[i].lua, "\\gen{typed}") > 0);
        evaluated x, y;
        CHECK(evaluate_document(source, &x) && evaluate_document(lua, &y));
        char label[32];
        snprintf(label, sizeof(label), "generated table %zu", i);
        CHECK(same_realized_tables(&x, &y, label));
        release_document(&x);
        release_document(&y);
    }

    /* A large table, every cell a doc.cell with options: each call's settings live in its own
     * VM scratch, collected as calls finish, on either engine. */
    {
        char source[4096];
        CHECK(snprintf(source, sizeof(source), frame,
                       "(function() local rows = {} for i = 1, 400 do rows[i] = doc.row{body = "
                       "{doc.cell{fill = 'sand', stroke = {top = 'ink', bottom = {paint = 'ink', "
                       "width = 0.5 * pt}}, body = 'r' .. i}, doc.cell{inset = {top = 1 * pt}, "
                       "body = 'x'}}} end return doc.table{header_rows = 1, column_widths = "
                       "{doc.fr(1), doc.fr(2)}, body = rows} end)()",
                       "\\gen{typed}") > 0);
        evaluated x;
        CHECK(evaluate_document(source, &x));
        if (!x.report.result)
            fprintf(stderr, "large table: document %d runtime %d content %d\n", x.report.outcome,
                    x.report.runtime.outcome, x.report.runtime.content_outcome);
        CHECK(x.report.result);
        const litryn_table *t = nth_table(&x.items, 0).table;
        CHECK(t && table_row(&x, 399).row && !table_row(&x, 400).row && t->columns == 2 &&
              !nth_table(&x.items, 1).table);
        release_document(&x);
    }

    /* Each refused where it is built, as the other constructors refuse: an unknown option, a
     * wrong value type, a row's value that is no cell, a caption between rows, a string for an
     * `fr` share, an empty list, a forwarded input as a bare cell, an `fr` of nothing. */
    static const char *const refused[] = {
        "doc.table{colour = 'x', body = {doc.row{body = {'a'}}}}",
        "doc.table{header_rows = 'x', body = {doc.row{body = {'a'}}}}",
        "doc.table{body = {'a'}}",
        "doc.table{body = {}}",
        ("doc.table{body = {doc.row{body = {'a'}}, doc.caption{body = 'c'}, doc.row{body = "
         "{'b'}}}}"),
        "doc.table{column_widths = {'2fr'}, body = {doc.row{body = {'a'}}}}",
        "doc.table{column_widths = {}, body = {doc.row{body = {'a'}}}}",
        "doc.table{body = {doc.row{body = {doc.forward(body)}}}}",
        "doc.table{body = {doc.row{body = {doc.heading{body = 'h'}}}}}",
        "doc.row{body = {}}",
        "doc.cell{span = 2}",
        "doc.cell{body = 'x', font_size = 2 * pt}",
        "doc.table{width = doc.fr(1), body = {doc.row{body = {'a'}}}}",
        /* A colour's channel past 255, or a record that is no `{r, g, b}` (no CMYK in Lua). */
        "doc.table{fill = {r = 256, g = 0, b = 0}, body = {doc.row{body = {'a'}}}}",
        ("doc.table{stroke = {top = {paint = {r = 1.5, g = 0, b = 0}}}, body = {doc.row{body = "
         "{'a'}}}}"),
        "doc.table{fill = {c = 0, m = 0, y = 0, k = 1}, body = {doc.row{body = {'a'}}}}",
        ("doc.table{body = {doc.row{body = {doc.cell{min_height = {r = 1, g = 2, b = 3}, body = "
         "'a'}}}}}"),
        ("doc.table{stroke = {top = {paint = 'ink', colour = 'x'}}, body = {doc.row{body = "
         "{'a'}}}}"),
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char source[4096];
        CHECK(snprintf(source, sizeof(source), frame, refused[i], "\\gen{typed}") > 0);
        evaluated x;
        CHECK(evaluate_document(source, &x));
        CHECK(call_in_error(&x.report, (size_t)(strstr(source, "\\gen{typed}") - source), 3199,
                            "was given something it does not take"));
        release_document(&x);
    }
    /* `doc.fr` takes a positive number and is a share, never a quantity. */
    static const char *const shares[] = {"doc.fr(0)", "doc.fr(-1)", "doc.fr('1')", "doc.fr(1) * 2"};
    for (size_t i = 0; i < sizeof(shares) / sizeof(shares[0]); ++i)
    {
        char source[4096];
        CHECK(snprintf(source, sizeof(source), frame, shares[i], "\\gen{typed}") > 0);
        evaluated x;
        CHECK(evaluate_document(source, &x));
        CHECK(
            call_in_error(&x.report, (size_t)(strstr(source, "\\gen{typed}") - source), 3199,
                          i == 3 ? "attempt to perform arithmetic" : "doc.fr was given something"));
        release_document(&x);
    }
    /* What realization reads as source does, it refuses as source does. */
    static const char *const unresolved[] = {
        "doc.table{header_rows = 2, body = {doc.row{body = {'a'}}}}",
        "doc.table{column_widths = {doc.fr(1)}, body = {doc.row{body = {'a', 'b'}}}}",
        "doc.table{body = {doc.row{body = {'a'}}, doc.row{body = {'a', 'b'}}}}",
        "doc.table{body = {doc.row{body = {doc.cell{rotation = 45, body = 'x'}}}}}",
        "doc.table{style = 'no-style', body = {doc.row{body = {'a'}}}}",
        "doc.table{fill = 'no-colour', body = {doc.row{body = {'a'}}}}",
        "doc.table{anchor = 'top', body = {doc.row{body = {'a'}}}}",
        "doc.table{stroke = {top = 'ink', width = 2 * pt}, body = {doc.row{body = {'a'}}}}",
        "doc.table{body = {doc.row{body = {doc.cell{row_span = 2, body = 'x'}}}}}",
    };
    for (size_t i = 0; i < sizeof(unresolved) / sizeof(unresolved[0]); ++i)
    {
        char source[4096];
        CHECK(snprintf(source, sizeof(source), frame, unresolved[i], "\\gen{typed}") > 0);
        evaluated x;
        CHECK(evaluate_document(source, &x));
        const bool stands_in = generated_stands_in(&x.report, source);
        if (!stands_in && x.report.outcome != LITRYN_DOCUMENT_REALIZATION)
            fprintf(stderr, "unresolved table %zu: document %d\n", i, x.report.outcome);
        CHECK(stands_in || (!x.report.result && x.report.outcome == LITRYN_DOCUMENT_REALIZATION));
        release_document(&x);
    }
    puts("PASS generated tables realize as the same tables written in source and refuse what "
         "source refuses, or stand in where their call does");
    return true;
}

/* A spelling grown in a heap buffer as large as a test's table needs. */
typedef struct spelled
{
    char *text;
    size_t length, capacity;
} spelled;

__attribute__((format(printf, 2, 3))) static bool spell(spelled *s, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    va_list again;
    va_copy(again, args);
    const int n = vsnprintf(NULL, 0, format, args);
    va_end(args);
    bool fits = n >= 0;
    if (fits && s->length + (size_t)n + 1 > s->capacity)
    {
        const size_t capacity = 2 * (s->length + (size_t)n + 1);
        char *grown = realloc(s->text, capacity);
        fits = grown != NULL;
        s->text = fits ? grown : s->text;
        s->capacity = fits ? capacity : s->capacity;
    }
    if (fits)
    {
        vsnprintf(s->text + s->length, s->capacity - s->length, format, again);
        s->length += (size_t)n;
    }
    va_end(again);
    return fits;
}

/* `count` copies of a text, its number for each `#`. */
static bool spell_copies(spelled *s, const char *text, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const char *from = text;
        for (const char *mark = strchr(from, '#'); mark; mark = strchr(from, '#'))
        {
            CHECK(spell(s, "%.*s%zu", (int)(mark - from), from, i));
            from = mark + 1;
        }
        CHECK(spell(s, "%s", from));
    }
    return true;
}

/* A text is evaluated as often with four mistakes of a kind as with hundreds, and each is told:
 * what is refused first stands in or is left out, and the rest of the text is read on for the
 * others before it is evaluated again. More than twice only where one shows once another stands
 * in. */
static bool mistakes_told_at_once(void)
{
    static const struct
    {
        const char *before, *open, *each, *close;
        size_t problems, evaluations, lowered;
    } cases[] = {
        {"", "", "\\block(nosuch: 1){a #}\n\n", "", 1, 2, 0},
        {"", "",
         "A \\format(font-weight: 700){b \\format(nosuch: 1){#}} \\format(size: red){c}.\n\n", "",
         2, 2, 0},
        {"", "", "A \\format(style: nosuch){#}.\n\n", "", 1, 2, 0},
        {"\\style(s#, font-weight: bold, align: middle)\n", "", "\\block(style: s#){a}\n\n", "", 2,
         2, 0},
        {"", "", "\\heading(level: 1){A \\blankline() #}\n\n", "", 0, 1, 1},
        {"\\let(e#: \"x\\n\\ny\")\n", "", "\\heading(level: 1){A \\e# b}\n\n", "", 1, 2, 0},
        {"", "\\list{", "\\item(nosuch: 1){#}\n", "}", 1, 2, 0},
        {"", "\\table{\\row{a | b}\n",
         "\\row{# | b | c}\n\\row(nosuch: 1){a | b}\n\\row{\\cell(span: 0){a} | b}\n"
         "\\row{a | \\cell(nosuch: 1){b}}\n",
         "}", 4, 2, 0},
        {"", "", "A\\footnote{b \\format(nosuch: 1){#}}.\n\n", "", 1, 2, 0},
        {"", "", "A\\endnote{b \\format(nosuch: 1){#}}.\n\n", "\\endnotes()", 1, 2, 0},
        /* What ends a heading's paragraph, told only once the \format before it stands in. */
        {"\\let(e#: \"x\\n\\ny\")\n", "",
         "\\heading(level: 1){\\format(nosuch: 1){a} \\e# #}\n\n\\block(nosuch: 1){a}\n\n", "", 3,
         3, 0},
    };

    const size_t counts[] = {4, test_size_reduced() ? 40 : 400};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        for (size_t k = 0; k < sizeof(counts) / sizeof(*counts); ++k)
        {
            spelled text = {0};
            CHECK(spell_copies(&text, cases[i].before, counts[k]) &&
                  spell(&text, "\\paginate(t){%s", cases[i].open) &&
                  spell_copies(&text, cases[i].each, counts[k]) &&
                  spell(&text, "%s}\n", cases[i].close));
            fixture f;
            litryn_publishing_report graph = {0};
            litryn_document_report r;
            CHECK(create(&f, text.text, 0));
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    f.authored, NULL, NULL, &graph) == LITRYN_OK &&
                  graph.result);
            litryn_document_request request = document_unlimited(document_request(&f));
            request.document.publishing = graph.result;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &r) == LITRYN_OK &&
                  r.result);
            litryn_publishing_view view;
            CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
            CHECK(misplaced_calls(&f, SIZE_MAX, counts[k] * cases[i].lowered));
            const size_t told = view.problem_count + litryn_document_unknown_count(r.result);
            if (r.evaluations != cases[i].evaluations || told != counts[k] * cases[i].problems)
            {
                fprintf(stderr, "case %zu, %zu copies: %zu evaluations, %zu problems\n", i,
                        counts[k], r.evaluations, told);
            }
            CHECK(r.evaluations == cases[i].evaluations && told == counts[k] * cases[i].problems);
            litryn_document_destroy(r.result);
            litryn_document_report_release(&r);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
            free(text.text);
        }
    }
    puts("PASS a text is evaluated as often with a few mistakes as with hundreds");
    return true;
}

/* A length as its inches and ems ("1/4", "0+1/2em"), "-" where `specified` is false. */
static bool say_length(spelled *s, const char *name, bool specified, litryn_quantity_length q)
{
    if (!specified)
    {
        return spell(s, " %s -", name);
    }
    return spell(s, " %s %s%llu", name, q.absolute.negative ? "-" : "",
                 (unsigned long long)q.absolute.numerator) &&
           (q.absolute.denominator < 2 || !q.absolute.numerator ||
            spell(s, "/%llu", (unsigned long long)q.absolute.denominator)) &&
           (!q.em.numerator || spell(s, "+%llu/%lluem", (unsigned long long)q.em.numerator,
                                     (unsigned long long)q.em.denominator));
}

/* What the paragraph starting with `text` is set with: its first text's size and weight and its
 * code face, then its indents, its spaces, its box's inset and the leader of its first stop. */
static bool say_paragraph(const evaluated *e, const char *text, spelled *s)
{
    const litryn_text_itemization_view *v = &e->items;
    const size_t n = strlen(text);
    for (size_t k = 0; k < v->paragraph_count; ++k)
    {
        const litryn_text_paragraph q_at = litryn_text_paragraph_get(v, k);
        const litryn_text_paragraph *q = &q_at;
        if (q->record->list_marker || q->logical_length < n ||
            !text_reads(v, q->logical_start, text, n))
        {
            continue;
        }
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(
                  v->typography, litryn_text_item_get(v, q->first_item).context, &c) == LITRYN_OK);
        const litryn_publishing_paragraph *d = q->record->paragraph_defaults;
        CHECK(say_length(s, "size", true, c.values->font_size) &&
              (c.values->weight != LITRYN_TYPOGRAPHY_BOLD || spell(s, " bold")));
        const size_t length = c.values->font_family.length;
        const char *family;
        CHECK(litryn_typography_get_text(v->typography, c.values->font_family, &family) ==
              LITRYN_OK);
        if (length >= 4 && !memcmp(family, "Code", 4))
        {
            CHECK(spell(s, " code over %.*s", (int)(length - 5), family + 5));
        }
        const char *features;
        CHECK(litryn_typography_get_text(v->typography, c.values->features, &features) ==
                  LITRYN_OK &&
              (!c.values->features.length ||
               spell(s, " %.*s", (int)c.values->features.length, features)));
        CHECK(say_length(s, "start", d->specified & (1u << LITRYN_PUBLISHING_START_INDENT),
                         d->start_indent) &&
              say_length(s, "end", d->specified & (1u << LITRYN_PUBLISHING_END_INDENT),
                         d->end_indent) &&
              say_length(s, "before", d->specified & (1u << LITRYN_PUBLISHING_SPACE_BEFORE),
                         d->lengths[LITRYN_PUBLISHING_SPACE_BEFORE]) &&
              say_length(s, "after", d->specified & (1u << LITRYN_PUBLISHING_SPACE_AFTER),
                         d->lengths[LITRYN_PUBLISHING_SPACE_AFTER]));
        if (d->box)
        {
            const litryn_paragraph_box *box = d->box;
            static const char *const sides[] = {"inset", ",", ",", ","};
            for (unsigned side = 0; side < 4; ++side)
            {
                CHECK(say_length(s, sides[side], true, box->inset[side]));
            }
        }
        if (d->specified & (1u << LITRYN_PUBLISHING_TAB_STOPS))
        {
            CHECK(spell(s, d->tab_stops == LITRYN_TAB_LIST_LINE_END_DOTS ? " dots" : " stops"));
        }
        return true;
    }
    return spell(s, " no such paragraph");
}

/* A box's painted edges, top, right, bottom and left, each its width as a share of an inch and its
 * colour where that is not black. */
static bool say_edges(const litryn_paragraph_box *box, spelled *s)
{
    for (unsigned k = 0; k < 4; ++k)
    {
        const bool painted =
            box->edged ? (box->edges.written & (1u << k)) && box->edges.edge[k].line.painted
                       : (box->paint.paints & LITRYN_PUBLISHING_STROKED) != 0;
        const litryn_quantity_length width =
            box->edged ? box->edges.edge[k].line.width : box->paint.lengths[4];
        CHECK(painted ? spell(s, " 1/%llu", (unsigned long long)width.absolute.denominator)
                      : spell(s, " -"));
        const litryn_u32 rgb = painted && box->edged ? box->edges.edge[k].line.rgb : 0;
        CHECK(!rgb || spell(s, "#%06x", (unsigned)rgb));
    }
    return true;
}

/* Each element's built-in look (LANGUAGE "Built-in looks"), in a 12pt document, and what its own
 * options, its style and its `for:` styles replace: the property they write, and no other. */
static bool built_in_looks(void)
{
    static const struct
    {
        const char *body, *text, *looks;
        const char *styles; /* NULL: none. */
    } cases[] = {
        {"Plain.", "Plain", " size 1/6 start - end - before - after -", NULL},
        /* Code: the release's code face over the text's own, smaller, and
         * its contextual alternates off beside the features of the text around it. */
        {"\\verbatim{let x}", "let x",
         " size 17/120 code over Requested Serif -calt start - end - before - after -", NULL},
        {"\\verb{let x}", "let x",
         " size 17/120 code over Requested Serif -calt start - end - before - after -", NULL},
        {"\\verbatim{let x}", "let x",
         " size 1/6 code over Requested Serif -calt start - end - before - after -",
         "\\style(for: \\verbatim, font-size: 12pt)"},
        {"\\verbatim{let x}", "let x", " size 17/120 -calt start - end - before - after -",
         "\\style(for: \\verbatim, font-family: \"Plain\")"},
        {"\\verbatim{let x}", "let x",
         " size 17/120 code over Requested Serif +calt start - end - before - after -",
         "\\style(for: \\verbatim, features: [\"calt\"])"},
        {"\\block(features: [\"zero\", \"calt\"]){\\verb{let x}}", "let x",
         " size 17/120 code over Requested Serif -calt+zero start - end - before - after -", NULL},
        /* A stand-in's bytes are the text's, no code. */
        {"\\nowhere{x}", "\\nowhere", " size 1/6 start - end - before - after -",
         "\\style(for: \\verb, font-size: 20pt)"},
        /* Notes; a footnote stands its area's gap below the rule. */
        {"A\\footnote{Note.}", "Note",
         " size 17/120 start 1/4 end - before - after - inset 1/18 , 0 , 0 , 0", NULL},
        {"A\\footnote{Note.}", "Note",
         " size 1/6 start 1/4 end - before - after - inset 1/18 , 0 , 0 , 0",
         "\\style(for: \\footnote, font-size: 1em)"},
        {"A\\endnote{Note.}\n\n\\endnotes", "Note", " size 17/120 start 1/4 end - before - after -",
         NULL},
        /* A footnote's body stands in its area, an endnote's where \\endnotes does. */
        {"\\block(start-indent: 1in, end-indent: 1in){A\\footnote{Note.}}", "Note",
         " size 17/120 start 1/4 end - before - after - inset 1/18 , 0 , 0 , 0", NULL},
        {"A\\endnote{Note.}\n\n\\block(start-indent: 1in, end-indent: 1in){\\endnotes}", "Note",
         " size 17/120 start 5/4 end 1 before - after -", NULL},
        /* A quote, and one in another. */
        {"\\quote{Said.}", "Said", " size 1/6 start 1/4 end 1/4 before - after -", NULL},
        {"\\quote{Said.\n\n\\quote{Again.}}", "Again",
         " size 1/6 start 1/2 end 1/2 before - after -", NULL},
        {"\\quote{Said.}", "Said", " size 1/6 start 1/4 end 0 before - after -",
         "\\style(for: \\quote, end-indent: 0pt)"},
        /* An em of the indent it is added to is of the text that has it. */
        {"\\block(start-indent: 2em){A \\format(font-size: 20pt){word.}\\quote(font-size: "
         "24pt){Said.}}",
         "Said", " size 1/3 start 7/12 end 1/4 before - after -", NULL},
        /* A caption below what it names, and above it. */
        {"\\figure{\\rectangle(width: 1in, height: 1in)\\caption{Cap.}}", "Figure 1",
         " size 1/6 start - end - before 1/12 after 1/6", NULL},
        {"\\figure{\\caption{Cap.}\\rectangle(width: 1in, height: 1in)}", "Figure 1",
         " size 1/6 start - end - before 1/12 after 1/12", NULL},
        {"\\table{\\row{a | b}\\caption{Cap.}}", "Table 1",
         " size 1/6 start - end - before 1/12 after 1/6", NULL},
        {"\\table{\\row{a | b}\\caption(space-before: 0pt){Cap.}}", "Table 1",
         " size 1/6 start - end - before 0 after 1/6", NULL},
        /* Equations. */
        {"\\equation{x}", "", " size 1/6 start - end - before 1/12 after 1/6 stops", NULL},
        /* Boxes: a fill insets every edge, a stroke those it draws; a written inset, its edges. */
        {"\\block(fill: black){B.}", "B.",
         " size 1/6 start - end - before - after - inset 1/18 , 1/18 , 1/18 , 1/18", NULL},
        {"\\block(stroke: black){B.}", "B.",
         " size 1/6 start - end - before - after - inset 1/18 , 1/18 , 1/18 , 1/18", NULL},
        {"\\block(stroke: (bottom: black)){B.}", "B.",
         " size 1/6 start - end - before - after - inset 0 , 0 , 1/18 , 0", NULL},
        {"\\block(stroke: black, inset: (top: 1in)){B.}", "B.",
         " size 1/6 start - end - before - after - inset 1 , 1/18 , 1/18 , 1/18", NULL},
        {"\\block(fill: black, inset: 0pt){B.}", "B.",
         " size 1/6 start - end - before - after - inset 0 , 0 , 0 , 0", NULL},
        {"\\block(fill: none, stroke: none){B.}", "B.",
         " size 1/6 start - end - before - after - inset 0 , 0 , 0 , 0", NULL},
        {"\\quote(fill: black){B.}", "B.",
         " size 1/6 start 1/4 end 1/4 before - after - inset 1/18 , 1/18 , 1/18 , 1/18", NULL},

    /* Contents: a step in for each level below the first listed, whatever its number. */
#define HEADINGS "\\heading(level: 2){Two}\\heading(level: 3){Three}\\heading(level: 4){Four}"
        {"\\contents" HEADINGS, "Two\t", " size 1/6 start - end - before 0 after 1/36 dots", NULL},
        {"\\contents" HEADINGS, "Three\t", " size 1/6 start 1/4 end - before 0 after 1/36 dots",
         NULL},
        {"\\contents" HEADINGS, "Four\t", " size 1/6 start 1/2 end - before 0 after 1/36 dots",
         NULL},
        {"\\contents(page-numbers: false)" HEADINGS, "Three",
         " size 1/6 start 1/4 end - before 0 after 1/36", NULL},
        {"\\block(start-indent: 1in){\\contents" HEADINGS "}", "Three\t",
         " size 1/6 start 5/4 end - before 0 after 1/36 dots", NULL},
        {"\\block(start-indent: 1in, end-indent: 1in){\\contents(style: own)" HEADINGS "}", "Two\t",
         " size 1/6 start 3/2 end 5/4 before 0 after 1/36 dots",
         "\\style(own, start-indent: 0.5in, end-indent: 0.25in)"},
        /* The contents' own style, then its level's, then every contents', then the look. */
        {"\\contents" HEADINGS, "Three\t", " size 1/6 bold start 1 end - before 0 after 1/36 dots",
         "\\style(for: \\contents(level: 3), font-weight: 700)\n"
         "\\style(for: \\contents, font-weight: 400, start-indent: 1in)"},
        {"\\contents" HEADINGS, "Two\t", " size 1/6 start 1 end - before 0 after 1/36 dots",
         "\\style(for: \\contents(level: 3), font-weight: 700)\n"
         "\\style(for: \\contents, font-weight: 400, start-indent: 1in)"},
        {"\\contents(style: own)" HEADINGS, "Three\t",
         " size 1/6 start 2 end - before 1 after 1/36 stops",
         "\\style(own, start-indent: 2in, tab-stops: (at: end, align: end))\n"
         "\\style(for: \\contents(level: 3), start-indent: 3in, space-before: 1in)\n"
         "\\style(for: \\contents, space-before: 3in)"}};
#undef HEADINGS
    bool as_listed = true;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        spelled source = {0}, said = {0};
        CHECK(spell(&source, "%s\n\\document(font-size: 12pt)\n\\paginate(p){%s}\n",
                    cases[k].styles ? cases[k].styles : "", cases[k].body));
        evaluated e;
        CHECK(evaluate_document(source.text, &e));
        CHECK(e.report.result && say_paragraph(&e, cases[k].text, &said));
        if (strcmp(said.text, cases[k].looks))
        {
            fprintf(stderr, "look %zu of %s:\n  %s\n  expected\n  %s\n", k, cases[k].body,
                    said.text, cases[k].looks);
        }
        as_listed = as_listed && !strcmp(said.text, cases[k].looks);
        release_document(&e);
        free(source.text);
        free(said.text);
    }
    CHECK(as_listed);
    puts("PASS built-in looks: code, notes, quotes, captions, equations, boxes and contents");
    return true;
}

/* A table's built-in lines and its header's (LANGUAGE "Built-in looks"), each property replaced by
 * itself alone, written in source and built in Lua: the table's edges, the last header row's and
 * the first's, and which rows are bold. */
static bool table_looks(void)
{
    static const struct
    {
        const char *options, *lua, *row, *lua_row, *looks;
    } cases[] = {
        {"", "", "", "", " 1/72 - 1/72 - rows - - - - - - - -"},
        {"(header-rows: 1)", "header_rows = 1, ", "", "",
         " 1/72 - 1/72 - rows - - 1/144 - bold - - - -"},
        {"(header-rows: 2)", "header_rows = 2, ", "", "",
         " 1/72 - 1/72 - rows - - - - bold - - 1/144 - bold"},
        {"(stroke: none)", "stroke = 'none', ", "", "", " - - - - rows - - - - - - - -"},
        {"(header-rows: 1, stroke: black)", "header_rows = 1, stroke = 'black', ", "", "",
         " 1/72 1/72 1/72 1/72 rows - - 1/144 - bold - - - -"},
        {"(stroke: (width: 2pt))", "stroke = {width = 2 * pt}, ", "", "",
         " 1/36 1/36 1/36 1/36 rows - - - - - - - -"},
        {"(stroke: (bottom: black))", "stroke = {bottom = 'black'}, ", "", "",
         " 1/72 - 1/72 - rows - - - - - - - -"},
        /* An edge record names the edges it changes; the others keep the look's. */
        {"(stroke: (bottom: none))", "stroke = {bottom = 'none'}, ", "", "",
         " 1/72 - - - rows - - - - - - - -"},
        {"(stroke: (left: (paint: (r: 200, g: 0, b: 0), width: 2pt)))",
         "stroke = {left = {paint = {r = 200, g = 0, b = 0}, width = 2 * pt}}, ", "", "",
         " 1/72 - 1/72 1/36#c80000 rows - - - - - - - -"},
        {"(header-rows: 1)", "header_rows = 1, ",
         "(stroke: (top: (paint: (r: 200, g: 0, b: 0), width: 2pt)))",
         "stroke = {top = {paint = {r = 200, g = 0, b = 0}, width = 2 * pt}}, ",
         " 1/72 - 1/72 - rows 1/36#c80000 - 1/144 - bold - - - -"},
        {"(header-rows: 1, header-style: plain)", "header_rows = 1, header_style = 'plain', ", "",
         "", " 1/72 - 1/72 - rows - - 1/144 - - - - -"},
        {"(header-rows: 1, header-style: ruled)", "header_rows = 1, header_style = 'ruled', ", "",
         "", " 1/72 - 1/72 - rows 1/72 - 1/144 - bold - - - -"},
        {"(header-rows: 1)", "header_rows = 1, ", "(stroke: none)", "stroke = 'none', ",
         " 1/72 - 1/72 - rows - - - - bold - - - -"}};

    bool as_listed = true;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        for (unsigned lua = 0; lua < 2; ++lua)
        {
            spelled source = {0}, said = {0};
            CHECK(spell(&source, "\\style(plain, font-weight: 400)\n"
                                 "\\style(ruled, stroke: (top: black))\n"));
            CHECK(lua ? spell(&source,
                              "\\command(gen, takes: inline, returns: blocks){"
                              "return doc.table{%sbody = {doc.row{%sbody = {'a', 'b'}}, "
                              "doc.row{body = {'c', 'd'}}, doc.row{body = {'e', 'f'}}}}}\n"
                              "\\paginate(p){\\gen{typed}}\n",
                              cases[k].lua, cases[k].lua_row)
                      : spell(&source,
                              "\\paginate(p){\\table%s{\\row%s{a | b}\\row{c | d}\\row{e | f}}}\n",
                              cases[k].options, cases[k].row));
            evaluated e;
            CHECK(evaluate_document(source.text, &e));
            if (!e.report.result)
            {
                fprintf(stderr, "table look %zu: %s refused\n", k, source.text);
            }
            CHECK(e.report.result);
            const litryn_typography_result *r = e.items.typography;
            const litryn_table *t = nth_table(&e.items, 0).table;
            CHECK(t && say_edges(&t->box, &said) && spell(&said, " rows"));
            static const char *const cells[] = {"a", "c"};
            for (unsigned row = 0; row < 2; ++row)
            {
                CHECK(say_edges(&table_row(&e, row).row->box, &said));
                for (size_t p = 0; p < e.items.paragraph_count; ++p)
                {
                    const litryn_text_paragraph q_at = litryn_text_paragraph_get(&e.items, p);
                    const litryn_text_paragraph *q = &q_at;
                    litryn_typography_context c;
                    if (q->logical_length != 1 ||
                        *text_at(&e.items, q->logical_start) != (unsigned char)cells[row][0])
                    {
                        continue;
                    }
                    CHECK(litryn_typography_get_context(
                              r, litryn_text_item_get(&e.items, q->first_item).context, &c) ==
                          LITRYN_OK);
                    CHECK(c.values->weight != LITRYN_TYPOGRAPHY_BOLD || spell(&said, " bold"));
                }
            }
            if (strcmp(said.text, cases[k].looks))
            {
                fprintf(stderr, "table look %zu%s:\n  %s\n  expected\n  %s\n", k,
                        lua ? " in Lua" : "", said.text, cases[k].looks);
            }
            as_listed = as_listed && !strcmp(said.text, cases[k].looks);
            release_document(&e);
            free(source.text);
            free(said.text);
        }
    }
    CHECK(as_listed);
    puts("PASS a table's lines and its header's look, each replaced by its own property");
    return true;
}

/* A cell's inset and edges, written in source and built in Lua: each side of a `cell-inset` record
 * over the built-in inset, and each side of the cell's own `inset` over its table's. */
static bool cell_looks(void)
{
    static const struct
    {
        const char *options, *lua, *cell, *lua_cell, *style, *looks;
    } cases[] = {
        {"", "", "(inset: 9pt)", "inset = 9 * pt, ", "",
         " table 1/36 , 1/18 , 1/36 , 1/18 cell 1/8 , 1/8 , 1/8 , 1/8 edges - - - -"},
        {"(cell-inset: (top: 9pt))", "cell_inset = {top = 9 * pt}, ", "(inset: (left: 9pt))",
         "inset = {left = 9 * pt}, ", "",
         " table 1/8 , 1/18 , 1/36 , 1/18 cell 1/8 , 1/18 , 1/36 , 1/8 edges - - - -"},
        {"(cell-inset: 6pt)", "cell_inset = 6 * pt, ",
         "(inset: (top: 0pt), stroke: (top: (paint: (r: 200, g: 0, b: 0), width: 2pt)))",
         "inset = {top = 0 * pt}, "
         "stroke = {top = {paint = {r = 200, g = 0, b = 0}, width = 2 * pt}}, ",
         "",
         " table 1/12 , 1/12 , 1/12 , 1/12 cell 0 , 1/12 , 1/12 , 1/12 edges 1/36#c80000 - - -"},
        /* The inset every cell's style writes, over its table's. */
        {"(cell-inset: 6pt)", "cell_inset = 6 * pt, ", "", "",
         "\\style(for: \\cell, inset: (right: 9pt))\n",
         " table 1/12 , 1/12 , 1/12 , 1/12 cell 1/12 , 1/8 , 1/12 , 1/12 edges - - - -"}};

    bool as_listed = true;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        for (unsigned lua = 0; lua < 2; ++lua)
        {
            spelled source = {0}, said = {0};
            CHECK(lua ? spell(&source,
                              "%s\\command(gen, takes: inline, returns: blocks){return doc.table{"
                              "%sbody = {doc.row{body = {doc.cell{%sbody = 'a'}, 'b'}}}}}\n"
                              "\\paginate(p){\\gen{typed}}\n",
                              cases[k].style, cases[k].lua, cases[k].lua_cell)
                      : spell(&source, "%s\\paginate(p){\\table%s{\\row{\\cell%s{a} | b}}}\n",
                              cases[k].style, cases[k].options, cases[k].cell));
            evaluated e;
            CHECK(evaluate_document(source.text, &e) && e.report.result);
            const litryn_table *t = nth_table(&e.items, 0).table;
            const litryn_table_part *cell = NULL;
            for (size_t i = 0; i < e.items.paragraph_count && !cell; ++i)
            {
                cell = table_place(&e.items, i).cell;
            }
            CHECK(cell);
            static const char *const table[] = {"table", ",", ",", ","};
            static const char *const own[] = {"cell", ",", ",", ","};
            for (unsigned side = 0; side < 4; ++side)
            {
                CHECK(say_length(&said, table[side], true, t->cell_inset[side]));
            }
            CHECK(cell->inset);
            for (unsigned side = 0; side < 4; ++side)
            {
                CHECK(say_length(&said, own[side], true, cell->box.inset[side]));
            }
            CHECK(spell(&said, " edges") && say_edges(&cell->box, &said));
            if (strcmp(said.text, cases[k].looks))
            {
                fprintf(stderr, "cell look %zu%s:\n  %s\n  expected\n  %s\n", k,
                        lua ? " in Lua" : "", said.text, cases[k].looks);
            }
            as_listed = as_listed && !strcmp(said.text, cases[k].looks);
            release_document(&e);
            free(source.text);
            free(said.text);
        }
    }
    CHECK(as_listed);
    puts("PASS a cell's inset keeps its table's, and a table's the built-in, where not written");
    return true;
}

/* A refused table: its problem at the bytes `at` of `source`, out of range, the table standing as
 * its bytes (LANGUAGE "Problems and their stand-ins"). */
static bool refused_at(const char *source, const char *at)
{
    fixture f;
    litryn_publishing_report graph = {0};
    litryn_document_report report;
    CHECK(story_report(&f, source, &graph, &report));
    CHECK(problem_says(&report, (size_t)(strstr(source, at) - source), "out of range"));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* A table has any number of columns (LANGUAGE §8): tables of 1, 63, 64, 65, 100 and 300 columns,
 * a cell spanning all of them and, past 70, one spanning 70, read in source and built in Lua
 * alike, each cell in its column and each paragraph in its cell; a cell spanning 300 rows stands
 * in its column of each, the others' cells beside it; a span or row span is any count from 1 an
 * unsigned word holds, refused past it at its value; and a failed allocation anywhere in reading a
 * wide table leaves nothing behind. */
static bool wide_tables(void)
{
    static const char frame[] = "\\command(gen, takes: inline, returns: blocks){ return %s }\n"
                                "\\paginate(s){Before.\n\n%s\n\nAfter.}\n";
    static const unsigned counts[] = {1, 63, 64, 65, 100, 300};
    for (size_t w = 0; w < sizeof(counts) / sizeof(counts[0]); ++w)
    {
        const unsigned n = counts[w];
        spelled table = {0}, lua = {0}, source = {0}, generated = {0};
        CHECK(spell(&table, "\\table{\n\\row{"));
        for (unsigned k = 0; k < n; ++k)
        {
            CHECK(spell(&table, "%s%s", k ? " | " : "", k % 10 ? "" : "c"));
        }
        CHECK(spell(&table, "}\n\\row{\\cell(span: %u){whole}}\n", n));
        if (n > 70)
        {
            CHECK(spell(&table, "\\row{\\cell(span: 70){wide}"));
            for (unsigned k = 70; k < n; ++k)
            {
                CHECK(spell(&table, " | x"));
            }
            CHECK(spell(&table, "}\n"));
        }
        CHECK(spell(&table, "}"));
        CHECK(spell(&lua,
                    "(function() local first, last = {}, {doc.cell{span = 70, body = 'wide'}} "
                    "for k = 1, %u do first[k] = (k - 1) %% 10 == 0 and 'c' or '' end "
                    "for k = 71, %u do last[#last + 1] = 'x' end "
                    "local rows = {doc.row{body = first}, doc.row{body = {doc.cell{span = %u, "
                    "body = 'whole'}}}} if %u > 70 then rows[3] = doc.row{body = last} end "
                    "return doc.table{body = rows} end)()",
                    n, n, n, n));
        CHECK(spell(&source, frame, "doc.text('unused')", table.text));
        CHECK(spell(&generated, frame, lua.text, "\\gen{typed}"));
        evaluated x, y;
        CHECK(evaluate_document(source.text, &x) && evaluate_document(generated.text, &y));
        char label[48];
        snprintf(label, sizeof(label), "a table of %u columns", n);
        CHECK(same_realized_tables(&x, &y, label));
        const litryn_typography_table_place first = table_row(&x, 0);
        const litryn_typography_table_place whole = table_row(&x, 1);
        const litryn_typography_table_place wide = table_row(&x, 2);
        CHECK(first.row && first.table->columns == n && !first.table->columns_written &&
              !first.columns && first.row->cells == n && !first.row->covered && whole.row &&
              whole.row->cells == 1 && !wide.row == (n <= 70) && !table_row(&x, 3).row);
        const litryn_table_cell *cells = litryn_table_row_cells(&first.in, first.row);
        for (unsigned k = 0; k < n; ++k)
        {
            CHECK(cells[k].column == k && cells[k].span == 1 && cells[k].row_span == 1 &&
                  cells[k].empty == (k % 10 != 0));
        }
        CHECK(litryn_table_row_cells(&whole.in, whole.row)[0].span == n);
        if (n > 70)
        {
            CHECK(wide.row->cells == n - 69);
            const litryn_table_cell *own = litryn_table_row_cells(&wide.in, wide.row);
            CHECK(own[0].column == 0 && own[0].span == 70 && own[1].column == 70 &&
                  own[n - 70].column == n - 1);
        }
        /* The first row's paragraphs: one a cell, in order, the last the row's last cell. */
        unsigned next = 0;
        for (size_t p = 0; p < x.items.paragraph_count; ++p)
        {
            const litryn_typography_table_place at = table_place(&x.items, p);
            CHECK(at.row != first.row || at.ordinal == next++);
        }
        CHECK(next == n);
        release_document(&x);
        release_document(&y);
        free(table.text);
        free(lua.text);
        free(source.text);
        free(generated.text);
    }

    /* A cell spanning 300 rows, its column covered in each of the others. */
    {
        spelled table = {0}, source = {0}, generated = {0};
        CHECK(spell(&table, "\\table{\n\\row{\\cell(row-span: 300){R} | b}\n"));
        for (unsigned k = 1; k < 300; ++k)
        {
            CHECK(spell(&table, "\\row{c}\n"));
        }
        CHECK(spell(&table, "}"));
        CHECK(spell(&source, frame, "doc.text('unused')", table.text));
        CHECK(spell(&generated, frame,
                    "(function() local rows = {doc.row{body = {doc.cell{row_span = 300, body = "
                    "'R'}, 'b'}}} for k = 2, 300 do rows[k] = doc.row{body = {'c'}} end return "
                    "doc.table{body = rows} end)()",
                    "\\gen{typed}"));
        evaluated x, y;
        CHECK(evaluate_document(source.text, &x) && evaluate_document(generated.text, &y));
        CHECK(same_realized_tables(&x, &y, "a cell spanning 300 rows"));
        const litryn_typography_table_place first = table_row(&x, 0);
        CHECK(first.row && first.table->columns == 2 && !table_row(&x, 300).row);
        CHECK(litryn_table_row_cells(&first.in, first.row)[0].row_span == 300);
        for (unsigned k = 1; k < 300; ++k)
        {
            const litryn_typography_table_place row = table_row(&x, k);
            CHECK(row.row && row.row->covered == 1 && row.row->cells == 1 &&
                  litryn_table_row_cells(&row.in, row.row)[0].column == 1);
        }
        bool spanning = false;
        for (size_t p = 0; p < x.items.paragraph_count; ++p)
        {
            const litryn_table_part *cell = table_place(&x.items, p).cell;
            spanning |= cell && cell->row_span == 300;
        }
        CHECK(spanning);
        release_document(&x);
        release_document(&y);
        free(table.text);
        free(source.text);
        free(generated.text);
    }

    /* Counts past an unsigned word, or past the table, are refused at their value. */
    CHECK(refused_at("\\paginate(s){\\table{\\row{\\cell(span: 4294967296){a}}}}\n", "4294967296"));
    CHECK(refused_at("\\paginate(s){\\table{\\row{\\cell(row-span: 4294967296){a}}}}\n",
                     "4294967296"));
    CHECK(
        refused_at("\\paginate(s){\\table{\\row{\\cell(row-span: 4294967295){a} | b}\n\\row{c}}}\n",
                   "4294967295"));
    CHECK(refused_at("\\paginate(s){\\table{\\row{\\cell(span: 0){a}}}}\n", "0){a}"));

    /* A failed allocation anywhere in reading a table of 65 columns, one spanning two rows and
     * one 64 columns, leaves nothing behind. */
    {
        spelled source = {0};
        CHECK(spell(&source, "\\paginate(s){\\table{\\row{\\cell(row-span: 2){R}"));
        for (unsigned k = 1; k < 65; ++k)
        {
            CHECK(spell(&source, " | x"));
        }
        CHECK(spell(&source, "}\n\\row{\\cell(span: 64){w}}}}\n"));
        fixture f;
        CHECK(create(&f, source.text, 0));
        litryn_publishing_report graph = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        request.document.story = 0;
        test_allocator_state memory = {0};
        litryn_document_report report;
        CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                  LITRYN_OK &&
              report.outcome == LITRYN_DOCUMENT_EVALUATED);
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(
                  litryn_content_realization_items(litryn_document_realization(report.result)),
                  &view) == LITRYN_OK);
        const litryn_table *t = nth_table(&view, 0).table;
        CHECK(t && t->columns == 65);
        const size_t attempts = memory.attempts;
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
        CHECK(!memory.live_count && !memory.metadata_error);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            memory = (test_allocator_state){.fail_on_attempt = fail};
            const litryn_document_report untouched = {.outcome = LITRYN_DOCUMENT_ASSEMBLY};
            report = untouched;
            CHECK(litryn_document_evaluate(test_allocator_make(&memory), &request, &report) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!memcmp(&report, &untouched, sizeof(report)) && !memory.live_count &&
                  !memory.metadata_error);
        }
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
        free(source.text);
    }
    puts("PASS a table takes any number of columns and its cells any span and row span, written "
         "or built in Lua; past an unsigned word refused at the value; a failed allocation "
         "leaves nothing");
    return true;
}

/* Colour, paint, outline, list and angle inputs (LANGUAGE §12 "Inputs"): what each argument is
 * in the calling document, what reaches Lua, and what is refused at the call. */
static bool input_kinds(void)
{
    static const char declared[] =
        "\\let(rust: (r: 180, g: 80, b: 40), river: (c: 100%%, m: 20%%, y: 0%%, k: 0%%))\n"
        "\\let(fade: \\linear-gradient([rust, black]), lens: \\ellipse(width: 1in, height: 1in))\n"
        "\\let(gaps: [3pt, left, \"x\", true], gutter: 4mm, card: (dashes: [1pt, 2pt]))\n"
        "\\command(probe, inputs: (tone: color, fill: paint, shape: geometry, dash: list,\n"
        "  turn: angle, ink: (r: 1, g: 2, b: 3), pair: [2mm, wide])){\n"
        "  local out = doc.show(tone) .. '|' .. doc.show(fill) .. '|' .. doc.show(shape) .. '|'\n"
        "  for _, v in ipairs(dash) do out = out .. doc.show(v) .. ',' end\n"
        "  return out .. '|' .. doc.show(turn) .. '|' .. doc.show(ink) .. '|' .. #pair .. pair[2]\n"
        "}\n"
        "\\paginate(s){%s}\n";

    static const struct
    {
        const char *call, *text;
    } admitted[] = {
        {"\\probe(tone: rust, fill: fade, shape: lens, dash: gaps, turn: 30deg)",
         "rust|fade|lens|3pt,left,x,true,|30deg|#010203|2wide"},
        {"\\probe(tone: (r: 7, g: 8, b: 9), fill: river, shape: lens, dash: card.dashes, turn: "
         "-2deg)",
         "#070809|river|lens|1pt,2pt,|-2deg|#010203|2wide"},
        {"\\probe(tone: black, fill: (r: 0, g: 0, b: 255), shape: lens, dash: [gutter, 1in, "
         "edge], turn: 0deg)",
         "black|#0000ff|lens|11.338582677165pt,72pt,edge,|0deg|#010203|2wide"},
    };

    static const char *const refused[] = {
        /* A CMYK colour written out, and a gradient written out, reach Lua by their names. */
        "\\probe(tone: (c: 1, m: 0, y: 0, k: 0), fill: rust, shape: lens, dash: [], turn: 1deg)",
        ("\\probe(tone: rust, fill: \\linear-gradient([rust, black]), shape: lens, dash: [], turn: "
         "1deg)"),
        /* A name of another kind, and kinds that do not meet. */
        "\\probe(tone: lens, fill: rust, shape: lens, dash: [], turn: 1deg)",
        "\\probe(tone: fade, fill: rust, shape: lens, dash: [], turn: 1deg)",
        "\\probe(tone: rust, fill: lens, shape: lens, dash: [], turn: 1deg)",
        "\\probe(tone: rust, fill: rust, shape: rust, dash: [], turn: 1deg)",
        "\\probe(tone: rust, fill: rust, shape: lens, dash: gutter, turn: 1deg)",
        "\\probe(tone: rust, fill: rust, shape: lens, dash: [[1]], turn: 1deg)",
        "\\probe(tone: rust, fill: rust, shape: lens, dash: [], turn: 1mm)",
        "\\probe(tone: nowhere, fill: rust, shape: lens, dash: [], turn: 1deg)",
    };
    for (size_t i = 0;
         i < sizeof(admitted) / sizeof(admitted[0]) + sizeof(refused) / sizeof(refused[0]); ++i)
    {
        const bool good = i < sizeof(admitted) / sizeof(admitted[0]);
        const char *call =
            good ? admitted[i].call : refused[i - sizeof(admitted) / sizeof(admitted[0])];
        char source[4096];
        CHECK(snprintf(source, sizeof(source), declared, call) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK);
        if (!graph.result)
            fprintf(stderr, "input kinds %zu: graph %d hint %d\n", i, graph.outcome, graph.hint);
        CHECK(graph.result);
        litryn_document_request request = document_request(&f);
        request.document.publishing = graph.result;
        litryn_document_report report;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (good)
        {
            if (!report.result)
                fprintf(stderr, "input kinds %zu: document %d runtime %d: %.*s\n", i,
                        report.outcome, report.runtime.outcome,
                        (int)report.runtime.diagnostic_length, report.diagnostic);
            CHECK(report.result);
            litryn_text_itemization_view view;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(report.result)),
                      &view) == LITRYN_OK);
            const bool same = view.utf8_length == strlen(admitted[i].text) &&
                              text_reads(&view, 0, admitted[i].text, view.utf8_length);
            char shown[256];
            if (!same)
                fprintf(stderr, "input kinds %zu: %s\n", i, text_copy(&view, shown, sizeof(shown)));
            CHECK(same);
            litryn_document_destroy(report.result);
        }
        else
        {
            CHECK(call_in_error(&report, (size_t)(strstr(source, "\\probe(tone") - source), 3038,
                                "option `"));
            litryn_document_destroy(report.result);
        }
        litryn_document_report_release(&report);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    /* A value or visual result stands where its kind does, a problem in text before any Lua. */
    static const char *const placed[] = {
        "\\command(w, returns: length){ 3 * mm }\nA \\w here.",
        "\\command(w, returns: visual){ error('never runs') }\nA \\w here.",
    };
    for (size_t i = 0; i < 2; ++i)
    {
        fixture f;
        CHECK(create(&f, placed[i], 0));
        const litryn_document_request q = document_request(&f);
        litryn_document_report r;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &q, &r) == LITRYN_OK);
        CHECK(call_in_error(&r, (size_t)(strstr(placed[i], "\\w here") - placed[i]), 3301,
                            i ? "This command returns a visual" : "This command returns a value") &&
              r.work.callbacks == 0);
        litryn_document_destroy(r.result);
        litryn_document_report_release(&r);
        destroy(&f);
    }
    puts("PASS colour, paint, outline, list and angle inputs, and value and visual results");
    return true;
}

/* A visual Lua sets in text is drawn by the graph read again with what that Lua made
 * (litryn_document_semantics_pictures). Composed by a graph that does not draw it, as when a
 * second Lua answer differs from the first, it is a problem at its call (3313), which stands as
 * its bytes, never drawn; the graph drawing it composes it. */
static bool generated_pictures(void)
{
    const char *source =
        "\\command(mark){ return doc.content{'x ', doc.rectangle{width = 4 * mm, height = 3 * mm, "
        "fill = 'black'}} }\n"
        "\\paginate(s){A \\mark() B}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request request = document_request(&f);
    request.document.publishing = graph.result;
    request.document.story = 0;
    litryn_document_semantics *semantics = NULL;
    CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL,
                                            &semantics) == LITRYN_OK &&
          semantics);
    const litryn_publishing_pictures *pictures = litryn_document_semantics_pictures(semantics);
    CHECK(pictures && pictures->count == 1 && pictures->items[0].in_text &&
          pictures->items[0].length ==
              strlen("\\rectangle(fill: black, height: 3mm, width: 4mm)") &&
          !memcmp(pictures->items[0].spelling, "\\rectangle(fill: black, height: 3mm, width: 4mm)",
                  pictures->items[0].length));
    const char *call = strstr(source, "\\mark()");
    CHECK(pictures->items[0].call.start == (size_t)(call - source));
    litryn_document_report report;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK);
    CHECK(problem_says(&report, (size_t)(call - source), "drew something other"));
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report drawn = {0};
    CHECK(litryn_publishing_build_values(litryn_allocator_system(), f.source, source_id, f.authored,
                                         NULL, NULL, NULL, NULL, pictures, NULL,
                                         &drawn) == LITRYN_OK &&
          drawn.result);
    request.document.publishing = drawn.result;
    request.document.pictures = pictures;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.result);
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    litryn_publishing_report_destroy(&drawn);
    litryn_document_semantics_release(semantics);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS a visual Lua sets in text is drawn by the graph read again, refused by one before");
    return true;
}

/* What Lua in text draws wrong stands in at each call that made it (LANGUAGE "Problems and their
 * stand-ins"), its bytes there with the one problem the graph found in what it drew, whatever is
 * wrong and however many calls make it; every picture that is right is drawn, one the same command
 * makes among them, and so is all other text. The graph is read as often for four hundred calls as
 * for four. */
static bool wrong_pictures_stand_alone(void)
{
    static const struct
    {
        const char *lua;
        unsigned code;
    } drawn[] = {
        {"doc.rectangle{width = 4 * mm}", 3014},
        {"doc.rectangle{width = 4 * mm, height = 4 * mm, fill = 'nosuch'}", 3029},
        {"doc.group{width = 4 * mm, height = 4 * mm, clip = 'nosuch', body = "
         "doc.rectangle{width = 1 * mm, height = 1 * mm}}",
         3404},
        {"doc.group{width = 4 * mm, height = 4 * mm, body = doc.ellipse{width = 1 * mm}}", 3014},
        {"doc.place{'patch'}", 3196},
        {"doc.place{'patch', size = 4 * mm, tone = 'nosuch'}", 3029},
        {"doc.place{'patch', size = 4 * mm, tone = 'sand', more = 3}", 3018},
        {"doc.group{width = 9 * mm, height = 9 * mm, body = doc.place{'patch', size = 'x', tone = "
         "'sand'}}",
         3029},
        {"doc.figure{doc.rectangle{width = 4 * mm}, doc.caption{body = 'x'}}", 3014},
        {"doc.image{file = 'nosuch.png', width = 4 * mm}", 3002},
    };

    for (size_t i = 0; i < sizeof(drawn) / sizeof(drawn[0]); ++i)
    {
        size_t builds = 0;
        for (size_t copies = 1; copies <= 400; copies *= copies == 4 ? 100 : 4)
        {
            const bool alone = strstr(drawn[i].lua, "figure") != NULL;
            litryn_vector source;
            CHECK(litryn_vector_init(&source, litryn_allocator_system(), 1, 1) == LITRYN_OK);
            char head[1024];
            int length = snprintf(
                head, sizeof(head),
                "\\let(sand: (r: 200, g: 180, b: 120))\n"
                "\\artwork(patch, inputs: (size: length, tone: color)){\\rectangle(x: 0mm, y: 0mm, "
                "width: size, height: 4mm, fill: tone)}\n"
                "\\command(gen, inputs: (right: false)%s){\n"
                "  if right then return %sdoc.place{'patch', size = 3 * mm, tone = 'sand'}%s end\n"
                "  return %s\n}\n"
                "\\paginate(s){%s\\gen(right: true)",
                alone ? ", returns: blocks" : "", alone ? "doc.figure{" : "", alone ? "}" : "",
                drawn[i].lua, alone ? "" : "Drawn: ");
            CHECK(length > 0 && (size_t)length < sizeof(head) &&
                  litryn_vector_append(&source, head, (size_t)length) == LITRYN_OK);
            for (size_t k = 0; k < copies; ++k)
            {
                static const char *const place[][2] = {{"\n\nWords ", " after."},
                                                       {"\n\n\\list{\\item{In ", " an item.}}"},
                                                       {"\n\nNoted\\footnote{In ", " a note.}"},
                                                       {"\n\n\\emph{Words ", " there}."}};
                static const char *const lines[][2] = {{"\n\n", ""},
                                                       {"\n\n\\list{\\item{\n", "\n}}"},
                                                       {"\n\nNoted\\footnote{\n", "\n}"},
                                                       {"\n\n\\block{\n", "\n}"}};
                length = snprintf(head, sizeof(head), "%s\\gen%s",
                                  alone ? lines[k % 4][0] : place[k % 4][0],
                                  alone ? lines[k % 4][1] : place[k % 4][1]);
                CHECK(length > 0 &&
                      litryn_vector_append(&source, head, (size_t)length) == LITRYN_OK);
            }
            CHECK(litryn_vector_append(&source, "}\n", 3) == LITRYN_OK);
            const char *const text = source.data;
            fixture f;
            CHECK(create(&f, text, 0));
            litryn_publishing_report graph = {0};
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    f.authored, NULL, NULL, &graph) == LITRYN_OK &&
                  graph.result);
            litryn_document_request request = document_unlimited(document_request(&f));
            request.document.publishing = graph.result;
            litryn_document_semantics *semantics = NULL;
            CHECK(litryn_document_semantics_collect(litryn_allocator_system(), &request, NULL,
                                                    &semantics) == LITRYN_OK &&
                  semantics);
            const litryn_publishing_pictures *const made =
                litryn_document_semantics_pictures(semantics);
            if (!made || made->count != copies + 1)
                fprintf(stderr, "picture %zu: %zu made by %zu calls\n", i, made ? made->count : 0,
                        copies);
            CHECK(made && made->count == copies + 1);
            litryn_publishing_report read = {0};
            CHECK(litryn_publishing_build_values(litryn_allocator_system(), f.source, source_id,
                                                 f.authored, NULL, NULL, NULL, NULL, made, NULL,
                                                 &read) == LITRYN_OK &&
                  read.outcome == LITRYN_PUBLISHING_READY && read.result);
            litryn_publishing_view view;
            CHECK(litryn_publishing_get(read.result, &view) == LITRYN_OK);
            if (view.problem_count != copies)
                fprintf(stderr, "picture %zu: %zu problems for %zu calls\n", i, view.problem_count,
                        copies);
            CHECK(view.problem_count == copies);
            const char *call = strstr(text, "\\gen(right: true)") + 1;
            for (size_t k = 0; k < copies; ++k)
            {
                const litryn_publishing_problem *const p = &view.problems[k];
                call = strstr(call, "\\gen") + 1;
                if (p->hint + 3000 != drawn[i].code || p->origin.start + 1 != (size_t)(call - text))
                    fprintf(stderr, "picture %zu: problem %u at %zu, expected %u at %zu\n", i,
                            (unsigned)p->hint + 3000, p->origin.start, drawn[i].code,
                            (size_t)(call - text) - 1);
                CHECK(p->made && p->hint + 3000 == drawn[i].code &&
                      p->origin.start + 1 == (size_t)(call - text) && p->origin.length == 4);
            }
            CHECK(copies == 1 || !builds || read.builds == builds);
            builds = copies == 1 ? 0 : read.builds;

            request.document.publishing = read.result;
            request.document.pictures = made;
            request.document.semantics = litryn_document_semantics_index(semantics);
            litryn_document_report report;
            CHECK(litryn_document_evaluate(litryn_allocator_system(), &request, &report) ==
                      LITRYN_OK &&
                  report.result);
            /* Each call its bytes; the graph has told what is wrong with it. */
            CHECK(litryn_document_problem_count(report.result) == copies &&
                  !litryn_document_unknown_count(report.result) && report.evaluations == 1);
            litryn_text_itemization_view items;
            CHECK(litryn_text_itemization_get(
                      litryn_content_realization_items(litryn_document_realization(report.result)),
                      &items) == LITRYN_OK);
            size_t bytes = 0, objects = 0;
            for (size_t k = 0; k < items.utf8_length; ++k)
            {
                bytes += text_reads(&items, k, "\\gen", 4);
                objects += text_reads(&items, k, "\xef\xbf\xbc", 3);
            }
            if (bytes != copies || objects != !alone)
                fprintf(stderr, "picture %zu: %zu calls' bytes of %zu, %zu objects\n", i, bytes,
                        copies, objects);
            CHECK(bytes == copies && objects == !alone); /* A figure's picture is no object. */
            litryn_document_destroy(report.result);
            litryn_document_report_release(&report);
            litryn_publishing_report_destroy(&read);
            litryn_document_semantics_release(semantics);
            litryn_publishing_report_destroy(&graph);
            destroy(&f);
            litryn_vector_destroy(&source);
        }
    }
    puts("PASS what Lua in text draws wrong stands in at every call that made it, one problem at "
         "each, the graph read no more often for more of them");
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--error-retry") == 0)
    {
        /* Keep semantic/resource errors and source replacement before allocator
         * retry: the allocator sweep alone misses the sanitizer failure. */
        if (!refusals() || !limits() || !source_updates() || !failures())
            return 1;
        puts("PASS document error/retry sequence");
        return 0;
    }
    if (argc != 1)
        return 2;
    if (!declared_commands() || !generated_vocabulary() || !generated_tables() || !wide_tables() ||
        !generated_semantics() || !generated_items() || !evaluated_references_outlive_graph() ||
        !long_numbering_formats() || !repeated_calls_stop_once() || !publishing_page_numbers() ||
        !publishing_paragraph_styles() || !publishing_named_styles() || !publishing_stories() ||
        !native_headings() || !literal_groups() || !literal_commands() || !heading_styles() ||
        !paragraph_composers() || !lua_block_scopes() || !table_inheritance() ||
        !cell_paragraph_options() || !nested_composition_order() || !source_preamble() ||
        !whole_source() || !held_results() || !held_failure() || !demand_and_isolation() ||
        !problem_stand_ins() || !problem_white_space() || !refusals() ||
        !presentation_provenance() || !limits() || !source_updates() || !work_axes() ||
        !construction_axes() || !failures() || !located_refusals() || !problems_stand_alone() ||
        !settings_stand_in() || !headings_keep_one_paragraph() ||
        !problems_stand_alone_in_options() || !features_left_out() || !options_left_out() ||
        !objects_left_out() || !unfinished_left_out() || !table_refusals() || !short_formats() ||
        !for_styles() || !own_styles() || !many_for_styles() || !text_lines() || !text_strokes() ||
        !space_kinds() || !call_kinds() || !failing_calls_stand_alone() ||
        !helpers_cost_their_calls() || !lua_longer_than_a_call_takes() ||
        !failed_calls_leave_nothing() || !needs_trust() || !characters_of_made_text() ||
        !quote_blocks() || !enclosing_indents() || !endnote_collection() || !label_styles() ||
        !indent_next_paragraphs() || !paragraphs_go_on() || !unknown_label_style_at_its_name() ||
        !caption_separators() || !nobreak_note_marks() || !note_source_positions() ||
        !indent_cascade() || !paragraph_boxes() || !input_kinds() || !shared_contexts() ||
        !generated_pictures() || !wrong_pictures_stand_alone() || !built_in_looks() ||
        !table_looks() || !cell_looks() || !mistakes_told_at_once())
        return 1;
    puts("PASS explicit source document evaluation");
    return 0;
}
