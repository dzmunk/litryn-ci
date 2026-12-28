#include "document_fixture.h"
#include "document_preview.h"
#include "forward_targets.h"
#include "library.h"
#include "png_fixture.h"
#include "story_document.h"
#include "text_bytes.h"
#include <stdlib.h>

static litryn_evaluated_limits preview_limits(void)
{
    return (litryn_evaluated_limits){4000000, 200000, 2000000, 1000, 64000000};
}

static bool check_preview(const char *text, unsigned mode, const char *const *expected,
                          size_t paragraphs, size_t calls, size_t components)
{
    fixture f;
    CHECK(create(&f, text, mode == 3 ? 2 : mode));
    if (mode == 3)
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    litryn_publishing_report graph;
    litryn_document_report document;
    CHECK(text_document(&f, text, &graph, &document));
    CHECK(document_text(document.result, expected, paragraphs));
    litryn_evaluated_report report;
    CHECK(litryn_document_preview(litryn_allocator_system(), document.result, NULL, UINT64_MAX,
                                  preview_limits(), &report) == LITRYN_OK &&
          report.outcome == LITRYN_EVALUATED_PROJECTED);
    const litryn_document_work work = document.work;
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_evaluated_snapshot v;
    CHECK(litryn_evaluated_get(report.view, &v) == LITRYN_OK && v.paragraph_count == paragraphs &&
          v.call_count == calls && v.component_count == components &&
          v.identity.publication == UINT64_MAX);
    for (size_t i = 0; i < paragraphs; ++i)
        CHECK(litryn_text_paragraph_get(&v.records, i).logical_length == strlen(expected[i]) &&
              memcmp(text_at(&v.records, litryn_text_paragraph_get(&v.records, i).logical_start),
                     expected[i], strlen(expected[i])) == 0);
    litryn_content_cursor at = {0};
    if (calls == 5 && components == 6)
    {
        const litryn_content_component third =
            litryn_content_component_at(v.records.chunks, &at, 3);
        const litryn_content_component fourth =
            litryn_content_component_at(v.records.chunks, &at, 4);
        CHECK(third.call == fourth.call && third.parent == 2 && fourth.parent == 2);
        const litryn_content_occurrence nested =
            litryn_evaluated_occurrence_at(&v, &at, third.occurrence);
        CHECK(nested.invocation && nested.has_reference && nested.call == 3 &&
              nested.placed.reference_call == 2);
        const litryn_command_presence second[] = {LITRYN_COMMAND_DEFAULTED,
                                                  LITRYN_COMMAND_SUPPLIED};
        for (size_t i = 0; i < 2; ++i)
        {
            const litryn_content_call x = litryn_content_call_at(v.records.chunks, &at, i);
            CHECK(
                x.field_count == 2 &&
                litryn_content_field_at(v.records.chunks, &at, x.first_field + 1).input.presence ==
                    second[i]);
        }
    }
    for (size_t i = 0; i < components; ++i)
        CHECK(litryn_content_component_at(v.records.chunks, &at, i).call < calls);
    CHECK(document.work.callbacks == work.callbacks && document.work.replays == work.replays);
    printf("preview integration mode=%u calls=%zu components=%zu callbacks=%zu "
           "projection=%zu/%zu/%zu\n",
           mode, calls, components, work.callbacks, report.work.bytes, report.work.records,
           report.work.visits);
    litryn_evaluated_destroy(report.view);
    return true;
}

static bool examples(const char *main_example)
{
    const char *expected[] = {"Opening paragraph.",
                              "This is Important: one sentence.",
                              "Note: First paragraph.",
                              "Second paragraph.",
                              "X / X",
                              "Before after.",
                              "Closing paragraph."};
    for (unsigned mode = 0; mode < 4; ++mode)
    {
        CHECK(check_preview(main_example, mode, expected, 7, 5, 6));
        const size_t n = strlen(main_example);
        char *bom = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), n + 4, 1, (void **)&bom) == LITRYN_OK);
        memcpy(bom, "\xef\xbb\xbf", 3);
        memcpy(bom + 3, main_example, n + 1);
        CHECK(check_preview(bom, mode, expected, 7, 5, 6));
        litryn_deallocate(litryn_allocator_system(), bom, n + 4, 1);
    }
    const char *cross[] = {"Before A.", "B. after."};
    CHECK(check_preview("Before \\b{A.\n\nB.} after.\n\n\\command(b, takes: blocks){ return "
                        "doc.strong({body=doc.forward(body)}) }",
                        0, cross, 2, 1, 1));
    const char *breaks[] = {"a \n\nb"};
    CHECK(check_preview("a\\space()\\newline()\\newline()b", 0, breaks, 1, 0, 0));
    for (unsigned newline = 0; newline < 2; ++newline)
    {
        char converted[8192];
        size_t length = 0;
        for (size_t i = 0; main_example[i] != '\0'; ++i)
        {
            CHECK(length + 2 < sizeof(converted));
            if (main_example[i] == '\n')
            {
                converted[length++] = '\r';
                if (newline == 0)
                    converted[length++] = '\n';
            }
            else
                converted[length++] = main_example[i];
        }
        converted[length] = '\0';
        CHECK(check_preview(converted, 0, expected, 7, 5, 6));
    }
    const char *plain[] = {"Plain."};
    CHECK(check_preview("Plain.", 0, plain, 1, 0, 0));
    CHECK(check_preview("", 0, NULL, 0, 0, 0));
    CHECK(check_preview("\\lua{return}", 0, NULL, 0, 0, 0));
    const char *hello[] = {"Hello, Litryn!"};
    CHECK(check_preview("\\command(hello){ return doc.content({doc.text('Hello, "
                        "'),doc.strong({body=doc.text('Litryn!')})}) }\n"
                        "\n"
                        "\\hello",
                        0, hello, 1, 1, 1));
    const char *pair[] = {"A / B — Comparison"};
    CHECK(check_preview("\\command(pair, inputs: (right: string, caption: string), takes: "
                        "inline){ return doc.content({body,doc.text(' / '),doc.text(right),"
                        "doc.text(' — '),doc.text(caption)}) }\n\n"
                        "\\pair(caption: \"Comparison\", right: \"B\"){A}",
                        0, pair, 1, 1, 1));
    const char *ambiguous[] = {"a b"};
    CHECK(check_preview("\\command(a){ return doc.text('a ') }\n"
                        "\\command(b){ return doc.text(' b') }\n"
                        "\n"
                        "\\a\\b",
                        0, ambiguous, 1, 2, 2));
    const char *unicode[] = {"😀é"};
    CHECK(check_preview("\\command(x){ return doc.text('\xf0\x9f\x98\x80"
                        "e\xcc\x81') }\n"
                        "\n"
                        "\\x",
                        0, unicode, 1, 1, 1));
    return true;
}

static bool failures(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(x, inputs: (s: \"prefix\"), takes: inline){ return "
                 "doc.content({doc.text(s),body}) }\n"
                 "\n"
                 "\\x{Body}",
                 0));
    litryn_document_report document;
    CHECK(document_success(&f, &document));
    CHECK(realization_text(litryn_document_realization(document.result), "prefixBody", NULL));
    test_allocator_state state = {0};
    litryn_evaluated_report good;
    CHECK(litryn_document_preview(test_allocator_make(&state), document.result, NULL, 123,
                                  preview_limits(), &good) == LITRYN_OK &&
          good.outcome == LITRYN_EVALUATED_PROJECTED);
    const size_t attempts = state.attempts;
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state bad = {.fail_on_attempt = fail};
        litryn_evaluated_report trial = {.view = good.view, .work = {.bytes = 12345}};
        CHECK(litryn_document_preview(test_allocator_make(&bad), document.result, NULL, 124,
                                      preview_limits(), &trial) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(trial.view == good.view && trial.work.bytes == 12345 && bad.live_count == 0 &&
              !bad.metadata_error);
        bad.fail_on_attempt = 0;
        CHECK(litryn_document_preview(test_allocator_make(&bad), document.result, NULL, 124,
                                      preview_limits(), &trial) == LITRYN_OK &&
              trial.outcome == LITRYN_EVALUATED_PROJECTED);
        litryn_evaluated_snapshot v;
        CHECK(litryn_evaluated_get(trial.view, &v) == LITRYN_OK && v.text_length == 10 &&
              text_reads(&v.records, 0, "prefixBody", 10));
        litryn_evaluated_destroy(trial.view);
        CHECK(bad.live_count == 0 && !bad.metadata_error);
    }
    litryn_evaluated_destroy(good.view);
    CHECK(state.live_count == 0 && !state.metadata_error);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    destroy(&f);
    puts("PASS document preview allocation failures and semantic retries");
    return true;
}

static bool work_axes(void)
{
    for (unsigned axis = 0; axis < 4; ++axis)
    {
        size_t previous_records = 0;
        size_t previous_callbacks = 0;
        for (size_t n = 1; n <= 64; n *= 8)
        {
            char source[16384] = {0};
            size_t length = 0;
            const char *setup = "\\command(x, takes: inline){ return body }\n"
                                "\n";
            if (axis == 2)
                setup = "\\command(x, takes: inline){ return doc.content({body,body}) }\n"
                        "\\command(b, takes: inline){ return doc.strong({body=body}) }\n"
                        "\n";
            if (axis == 3)
                setup = "\\command(x, inputs: (s: string)){ return doc.text('ok') }\n"
                        "\n";
            memcpy(source, setup, strlen(setup));
            length = strlen(setup);
            size_t expected_calls = 1;
            size_t expected_components = 1;
            size_t expected_length = 0;
            if (axis == 0)
            {
                for (size_t j = 0; j < n; ++j)
                    source[length++] = 'a';
                memcpy(source + length, " \\x{X}", 6);
                length += 6;
                expected_length = n + 2;
            }
            else if (axis == 1)
            {
                for (size_t j = 0; j < n; ++j)
                {
                    memcpy(source + length, "\\x{X}", 5);
                    length += 5;
                }
                expected_calls = n;
                expected_components = n;
                expected_length = n;
            }
            else if (axis == 2)
            {
                memcpy(source + length, "\\x{", 3);
                length += 3;
                for (size_t j = 0; j < n; ++j)
                {
                    memcpy(source + length, "\\b{X}", 5);
                    length += 5;
                }
                source[length++] = '}';
                expected_calls = n + 1;
                expected_components = 2 * n + 1;
                expected_length = 2 * n;
            }
            else
            {
                memcpy(source + length, "\\x(s: \"", 7);
                length += 7;
                for (size_t j = 0; j < n; ++j)
                    source[length++] = 'a';
                memcpy(source + length, "\")", 2);
                length += 2;
                expected_length = 2;
            }
            source[length] = '\0';
            fixture f;
            CHECK(create(&f, source, 0));
            litryn_document_report document;
            CHECK(document_success(&f, &document));
            litryn_evaluated_report preview;
            CHECK(litryn_document_preview(litryn_allocator_system(), document.result, NULL, 100 + n,
                                          preview_limits(), &preview) == LITRYN_OK &&
                  preview.outcome == LITRYN_EVALUATED_PROJECTED);
            litryn_evaluated_snapshot v;
            CHECK(litryn_evaluated_get(preview.view, &v) == LITRYN_OK);
            CHECK(v.call_count == expected_calls && v.component_count == expected_components &&
                  v.text_length == expected_length);
            CHECK(document.work.callbacks == expected_calls &&
                  document.work.replays == expected_calls);
            if (n > 1)
            {
                if (axis == 0 || axis == 3)
                    CHECK(document.work.callbacks == previous_callbacks);
                else
                    CHECK(document.work.callbacks > previous_callbacks);
                CHECK(v.work.records >= previous_records);
            }
            printf("preview axis=%u n=%zu callbacks=%zu replays=%zu realized=%zu "
                   "projection_bytes=%zu records=%zu visits=%zu peak=%zu\n",
                   axis, n, document.work.callbacks, document.work.replays,
                   document.work.realization.native_visits +
                       document.work.realization.authored_visits,
                   v.work.bytes, v.work.records, v.work.visits, v.work.peak_bytes);
            previous_records = v.work.records;
            previous_callbacks = document.work.callbacks;
            litryn_evaluated_destroy(preview.view);
            litryn_document_destroy(document.result);
            litryn_document_report_release(&document);
            destroy(&f);
        }
    }
    return true;
}

static bool forwarding(void)
{
    const struct
    {
        const char *expression, *text;
        size_t forwards, placements, editable;
    } cases[] = {
        {"body", "A", 0, 1, 0},
        {"doc.forward(body)", "A", 1, 1, 1},
        {"doc.strong({body=doc.forward(body)})", "A", 1, 1, 1},
        {"doc.content({doc.forward(body),doc.text(' / '),doc.forward(body)})", "A / A", 2, 2, 0},
        {"doc.content({doc.forward(body),doc.text(' / '),body})", "A / A", 1, 2, 0},
        {"doc.content({body})", "A", 0, 1, 0},
        {"doc.strong({body=body})", "A", 0, 1, 0},
        {"doc.text('A')", "A", 0, 0, 0},
        {"(function() local shared=doc.forward(body); return "
         "doc.content({shared,doc.text(' / '),shared}) end)()",
         "A / A", 2, 2, 0}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[1024];
        CHECK(snprintf(source, sizeof(source),
                       "\\command(identity, takes: inline){ return %s }\n\n\\identity{A}",
                       cases[i].expression) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_report d;
        CHECK(document_success(&f, &d));
        const char *expected[] = {cases[i].text};
        CHECK(document_text(d.result, expected, 1));
        litryn_evaluated_report p;
        CHECK(litryn_document_preview(litryn_allocator_system(), d.result, NULL, 100,
                                      preview_limits(), &p) == LITRYN_OK &&
              p.view != NULL);
        litryn_forward_targets targets = {0};
        CHECK(litryn_visual_targets_create(litryn_allocator_system(), p.view, f.source, f.syntax,
                                           f.authored,
                                           (litryn_forward_limits){1000, 10000, 100000, 16000000,
                                                                   10000, 1000000, 10000, 10000},
                                           (litryn_visual_admission){0}, &targets) == LITRYN_OK);
        CHECK(litryn_forward_target_count(&targets) == cases[i].editable);
        if (i == 1)
        {
            litryn_forward_limits limits = {
                1, targets.mapping_count, targets.visits, 16000000, 10000, 1000000, 10000, 10000};
            test_allocator_state memory = {0};
            litryn_forward_targets copy = {0};
            CHECK(litryn_visual_targets_create(test_allocator_make(&memory), p.view, f.source,
                                               f.syntax, f.authored, limits,
                                               (litryn_visual_admission){0}, &copy) == LITRYN_OK &&
                  litryn_forward_target_count(&copy) == 1);
            size_t attempts = memory.attempts;
            litryn_forward_targets_destroy(&copy);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                copy = targets;
                CHECK(litryn_visual_targets_create(test_allocator_make(&memory), p.view, f.source,
                                                   f.syntax, f.authored, limits,
                                                   (litryn_visual_admission){0},
                                                   &copy) == LITRYN_ERROR_OUT_OF_MEMORY &&
                      copy.rows.sequence == targets.rows.sequence &&
                      copy.authorities.data == targets.authorities.data && !memory.live_count);
                memory.fail_on_attempt = 0;
            }
            copy = targets;
            --limits.visits;
            CHECK(litryn_visual_targets_create(
                      litryn_allocator_system(), p.view, f.source, f.syntax, f.authored, limits,
                      (litryn_visual_admission){0}, &copy) == LITRYN_ERROR_LIMIT &&
                  copy.rows.sequence == targets.rows.sequence &&
                  copy.authorities.data == targets.authorities.data);
            limits.visits += 2;
            CHECK(litryn_visual_targets_create(litryn_allocator_system(), p.view, f.source,
                                               f.syntax, f.authored, limits,
                                               (litryn_visual_admission){0}, &copy) == LITRYN_OK);
            litryn_forward_targets_destroy(&copy);
            limits.storage_bytes = 1;
            copy = targets;
            CHECK(litryn_visual_targets_create(
                      litryn_allocator_system(), p.view, f.source, f.syntax, f.authored, limits,
                      (litryn_visual_admission){0}, &copy) == LITRYN_ERROR_LIMIT &&
                  copy.rows.sequence == targets.rows.sequence &&
                  copy.authorities.data == targets.authorities.data);
            CHECK(!memory.metadata_error);
            printf("forward target capture visits=%zu planner records=%zu bytes=%zu allocation "
                   "sites=%zu\n",
                   targets.visits, targets.planner_records, targets.planner_bytes, attempts);
        }
        litryn_forward_targets_destroy(&targets);
        litryn_document_destroy(d.result);
        litryn_document_report_release(&d);
        destroy(&f);
        litryn_evaluated_snapshot v;
        CHECK(litryn_evaluated_get(p.view, &v) == LITRYN_OK);
        CHECK(v.forward_count == cases[i].forwards);
        litryn_content_cursor called = {0};
        CHECK(litryn_content_field_at(v.records.chunks, &called, 0).appearances ==
              cases[i].placements);
        for (size_t j = 0; j < v.forward_count; ++j)
            CHECK(litryn_content_forward_at(v.records.chunks, &called, j).repeated ==
                  (cases[i].placements != 1));
        litryn_evaluated_mapping_cursor at = {0};
        for (size_t j = 0; j < v.mapping_count; ++j)
        {
            const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(&v, &at, j);
            if (m.source.logical_length && m.source.logical_start == 0)
                CHECK(m.placed.forward == (cases[i].forwards == 0 ? SIZE_MAX : 0));
        }
        litryn_evaluated_destroy(p.view);
    }
    const char *bad[] = {"doc.text('generated')",
                         "doc.content({body})",
                         "doc.strong({body=body})",
                         "doc.forward(body)",
                         "nil",
                         "body,body"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    {
        char source[1024];
        CHECK(snprintf(source, sizeof(source),
                       "\\command(identity, takes: inline){ return doc.forward(%s) }\n"
                       "\n"
                       "\\identity{A}",
                       bad[i]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_document_request r = document_request(&f);
        litryn_document_report d;
        CHECK(litryn_document_evaluate(litryn_allocator_system(), &r, &d) == LITRYN_OK && d.result);
        CHECK(litryn_document_unknown_count(d.result) == 1);
        litryn_document_destroy(d.result);
        litryn_document_report_release(&d);
        destroy(&f);
    }
    return true;
}

static bool locate_text(void *user, litryn_authored_handle text, litryn_u64 *token)
{
    litryn_authored_locator locator;
    if (litryn_authored_locator_from_handle(user, text, &locator) != LITRYN_OK)
    {
        return false;
    }
    *token = locator.token;
    return true;
}

/* One composition of a story among the passes of a compile: its document and the view of it. */
typedef struct pass
{
    litryn_document_report document;
    litryn_evaluated_report preview;
} pass;

static litryn_result pass_make(litryn_allocator a, litryn_document_request q, const pass *last,
                               pass *out)
{
    *out = (pass){0};
    q.last = last ? last->preview.view : NULL;
    litryn_result r = litryn_document_evaluate(a, &q, &out->document);
    if (r == LITRYN_OK && out->document.result)
    {
        r = litryn_document_preview(a, out->document.result, q.last, 1, preview_limits(),
                                    &out->preview);
    }
    return r;
}

static void pass_drop(pass *p)
{
    litryn_evaluated_destroy(p->preview.view);
    litryn_document_destroy(p->document.result);
    litryn_document_report_release(&p->document);
    *p = (pass){0};
}

/* Whether `now`, driven from `last`, made `count` of its chunks and is what `whole` is. */
static bool pass_driven(const pass *now, const pass *last, const pass *whole, size_t count,
                        const char *const *expected, size_t paragraphs)
{
    CHECK(now->document.result && whole->document.result && now->preview.view);
    CHECK(now->document.local == LITRYN_CONTENT_DRIVE_TAKEN &&
          litryn_document_driven_from(now->document.result, last->preview.view));
    CHECK(document_text(whole->document.result, expected, paragraphs) &&
          document_text(now->document.result, expected, paragraphs));
    const litryn_content_realization *made = litryn_document_realization(now->document.result);
    CHECK(litryn_driver_sequence_equal(
        litryn_content_realization_chunks(made),
        litryn_content_realization_chunks(litryn_document_realization(whole->document.result))));
    litryn_content_realized from;
    CHECK(litryn_evaluated_realized(last->preview.view, &from) == LITRYN_OK);
    litryn_content_driven driven;
    CHECK(litryn_content_realization_driven(made, from.records.chunks, &driven) &&
          driven.made_count == count);
    litryn_evaluated_snapshot v;
    CHECK(litryn_evaluated_get(now->preview.view, &v) == LITRYN_OK &&
          v.paragraph_count == paragraphs);
    return true;
}

/* A text that reads pages: what it shows with its heading on page 1 and on page 7, how many chunks
 * show that page, and how many calls in these. */
typedef struct paged_text
{
    const char *source;
    const char *first[7], *later[7];
    size_t paragraphs, made, calls;
} paged_text;

/* A story composed again at the revision it was: with every page where it was it takes every chunk
 * of the pass before, and with a heading set on another page it makes those that show its page
 * alone, and runs their calls alone. Each allocation of that failed in turn leaves the pass before
 * as it was. Where a total bounds the document's calls it runs them all. */
static bool later_pass(const paged_text *text, size_t *failed_at)
{
    const char *const source = text->source;
    const char *const *const first = text->first;
    const char *const *const later = text->later;
    const size_t paragraphs = text->paragraphs;
    const litryn_allocator system = litryn_allocator_system();
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(system, f.source, source_id, f.authored, NULL, NULL,
                                            &graph) == LITRYN_OK &&
          graph.result);
    litryn_document_request q = document_request(&f);
    q = text->calls ? document_unlimited(q) : q;
    q.document.publishing = graph.result;
    q.text =
        (litryn_text_reuse){.locate = locate_text, .locate_user = f.authored, .chunks = system};
    pass was;
    CHECK(pass_make(system, q, NULL, &was) == LITRYN_OK &&
          document_text(was.document.result, first, paragraphs));

    /* No edit, and nothing it reads changed. */
    litryn_document_request again = q;
    again.change = (litryn_story_change){.stated = true, .numbered = true};
    again.document.semantic_last = litryn_publishing_semantics(graph.result)->numbers;
    again.document.semantic_revision = q.revision;
    pass now;
    CHECK(pass_make(system, again, &was, &now) == LITRYN_OK &&
          pass_driven(&now, &was, &was, 0, first, paragraphs) && !now.document.work.replays);
    pass_drop(&now);

    /* The heading on page 7. */
    char heading[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
    litryn_semantic_page_entry(litryn_semantic_at(litryn_publishing_semantics(graph.result), 0),
                               heading);
    const litryn_semantic_page rows[] = {{.label = heading, .page = "7"},
                                         {.label = "here", .page = "7"}};
    const litryn_semantic_pages pages = {
        .items = rows, .count = sizeof(rows) / sizeof(*rows), .placed = true};
    q.document.pages = again.document.pages = &pages;
    pass whole;
    CHECK(pass_make(system, q, NULL, &whole) == LITRYN_OK);
    CHECK(pass_make(system, again, &was, &now) == LITRYN_OK &&
          pass_driven(&now, &was, &whole, text->made, later, paragraphs) &&
          now.document.work.replays == text->calls &&
          litryn_document_call_count(now.document.result) == text->calls);
    pass_drop(&now);
    if (text->calls)
    {
        litryn_document_request bounded = again;
        bounded.limits.calls = 1000;
        CHECK(pass_make(system, bounded, &was, &now) == LITRYN_OK &&
              document_text(now.document.result, later, paragraphs) &&
              !litryn_document_driven(now.document.result) &&
              now.document.work.replays == whole.document.work.replays);
        pass_drop(&now);
    }

    /* A pass that fails leaves the one before it as it was. */
    size_t failures = 0;
    for (bool failed = true; failed; failures += failed)
    {
        test_allocator_state memory = {.fail_on_attempt = failures + 1};
        const litryn_result r = pass_make(test_allocator_make(&memory), again, &was, &now);
        failed = memory.attempts > failures;
        CHECK(r == (failed ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_OK));
        CHECK(failed || pass_driven(&now, &was, &whole, text->made, later, paragraphs));
        pass_drop(&now);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    CHECK(document_text(was.document.result, first, paragraphs));
    pass_drop(&whole);
    pass_drop(&was);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    *failed_at = failures;
    return true;
}

/* The paragraph of a reference and the entry of a contents show a page; a call to no command and a
 * value in error beside the reference are met again with it, and stand in there; and a command's
 * call beside it, or one that shows it from its body, runs again with it. */
static bool later_passes(void)
{
    static const paged_text texts[] = {
        {"\\paginate(s){First words.\n\n\\heading(here){Title}\n\n"
         "See page \\ref(here, show: page) for it.\n\nOther words.\n\n"
         "\\contents(page-numbers: true)\n\nLast words.}\n",
         {"First words.", "Title", "See page 1 for it.", "Other words.", "Title\t1", "Last words."},
         {"First words.", "Title", "See page 7 for it.", "Other words.", "Title\t7", "Last words."},
         6,
         2,
         0},
        {"\\paginate(s){First \\nosuch{words}.\n\n\\heading(here){Title}\n\n"
         "On \\ref(here, show: page) an \\nosuch{x}.\n\nOther \\color(nocolour){words}.\n\n"
         "On \\ref(here, show: page) a \\color(nocolour){y}.\n\nLast words.}\n",
         {"First \\nosuch{words}.", "Title", "On 1 an \\nosuch{x}.",
          "Other \\color(nocolour){words}.", "On 1 a \\color(nocolour){y}.", "Last words."},
         {"First \\nosuch{words}.", "Title", "On 7 an \\nosuch{x}.",
          "Other \\color(nocolour){words}.", "On 7 a \\color(nocolour){y}.", "Last words."},
         6,
         2,
         0},
        {"\\command(term, takes: inline){ return doc.strong{body = doc.forward(body)} }\n"
         "\\command(twice, takes: inline){\n"
         "  return doc.content{doc.forward(body), ' and ', doc.forward(body)}\n}\n"
         "\\paginate(s){First \\term{words}.\n\n\\heading(here){Title}\n\n"
         "On \\term{\\ref(here, show: page)} a \\term{y}.\n\nOther \\term{words}.\n\n"
         "On \\twice{\\ref(here, show: page)}.\n\nLast words.}\n",
         {"First words.", "Title", "On 1 a y.", "Other words.", "On 1 and 1.", "Last words."},
         {"First words.", "Title", "On 7 a y.", "Other words.", "On 7 and 7.", "Last words."},
         6,
         2,
         3},
    };
    size_t failures[3];
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(later_pass(&texts[i], &failures[i]));
    }
    printf("PASS a later pass over a story takes every chunk but those that show a page that "
           "moved, problems in them standing in and only their calls run; %zu, %zu and %zu "
           "allocation failures leave the pass before\n",
           failures[0], failures[1], failures[2]);
    return true;
}

/* The graph of the fixture's source with the files of `bank`, made from `last`, a graph of the same
 * source, where there is one: its Lua's calls answered by `drawn`, a visual's spelling, by `length`
 * and by four, or with no `drawn` stood in for. */
static bool outside_graph(const fixture *f, const litryn_library_bank *bank, const char *drawn,
                          litryn_quantity length, const litryn_publishing *last,
                          litryn_publishing_report *out)
{
    const litryn_allocator system = litryn_allocator_system();
    const litryn_quantity four = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {4, 1, false}};
    litryn_publishing_lua_values *values = NULL;
    CHECK(litryn_publishing_lua_values_create(system, &values) == LITRYN_OK);
    if (!drawn)
    {
        litryn_publishing_lua_values_stand_in(values);
    }
    const litryn_publishing_derivation from =
        litryn_publishing_recount(last, f->source, source_id, f->authored, false);
    for (bool missed = true; missed;)
    {
        CHECK(litryn_publishing_build_values(system, f->source, source_id, f->authored, NULL, bank,
                                             values, NULL, last ? &from : NULL, out) == LITRYN_OK);
        const size_t misses = drawn ? litryn_publishing_lua_values_misses(values) : 0;
        missed = misses != 0;
        for (size_t i = 0; i < misses; ++i)
        {
            litryn_publishing_lua_miss miss;
            CHECK(litryn_publishing_lua_values_miss(values, i, &miss) == LITRYN_OK);
            CHECK((miss.visual
                       ? litryn_publishing_lua_values_draw(values, i, LITRYN_PUBLISHING_LUA_VALUE,
                                                           (const unsigned char *)drawn,
                                                           strlen(drawn))
                       : litryn_publishing_lua_values_answer(
                             values, i, LITRYN_PUBLISHING_LUA_VALUE,
                             miss.kind == LITRYN_QUANTITY_LENGTH ? length : four)) == LITRYN_OK);
        }
        if (missed)
        {
            litryn_publishing_report_destroy(out);
        }
    }
    litryn_publishing_lua_values_destroy(values);
    CHECK(out->outcome == LITRYN_PUBLISHING_READY && out->result);
    return true;
}

/* Whether two passes hold the same text and objects, each context with the same first indent. */
static bool passes_equal(const pass *a, const pass *b)
{
    const litryn_text_itemization *x =
        litryn_content_realization_items(litryn_document_realization(a->document.result));
    const litryn_text_itemization *y =
        litryn_content_realization_items(litryn_document_realization(b->document.result));
    litryn_text_itemization_view u;
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(x, &u) == LITRYN_OK &&
          litryn_text_itemization_get(y, &v) == LITRYN_OK);
    const size_t count = litryn_typography_context_count(u.typography);
    bool same = litryn_text_itemization_equal(x, y) &&
                count == litryn_typography_context_count(v.typography);
    for (size_t i = 0; same && i < count; ++i)
    {
        litryn_typography_context c;
        litryn_typography_context d;
        CHECK(litryn_typography_get_context(u.typography, i, &c) == LITRYN_OK &&
              litryn_typography_get_context(v.typography, i, &d) == LITRYN_OK);
        same = !c.paragraph_defaults == !d.paragraph_defaults &&
               (!c.paragraph_defaults ||
                litryn_quantity_length_same(c.paragraph_defaults->first_indent,
                                            d.paragraph_defaults->first_indent));
    }
    return same;
}

/* A story composed again at the revision it was, with another graph of the same source: one made
 * from the same files and answers takes the pass before whole; one whose Lua is trusted since, or
 * one of its files other bytes, which no byte of the source tells, takes none of it. */
static bool graphs_of_other_files_or_lua(void)
{
    static const char source[] =
        "\\command(badge, inputs: (w: 3mm), returns: visual){ return 1 }\n"
        "\\command(wide, returns: length){ return 1 }\n"
        "\\command(count, returns: number){ return 1 }\n"
        "\\let(total: \\count())\n"
        "\\paginate(s){First words.\n\nA \\badge(w: 2mm) stands here.\n\nThere are \\total in "
        "all.\n\n\\block(first-indent: \\wide()){Set in by it.}\n\nA \\image(\"a.png\") "
        "too.\n\nLast words.}\n";
    static const char drawn[] = "\\rectangle(x: 0mm, y: 0mm, width: 2mm, height: 3mm)";
    const litryn_quantity length = {.kind = LITRYN_QUANTITY_LENGTH,
                                    .as.length = {{20, 127, false}, {0, 1, false}}};
    const litryn_allocator system = litryn_allocator_system();
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    unsigned char file[PNG_FIXTURE_BYTES];
    CHECK(litryn_library_bank_create(system, &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "a.png", file,
                                           png_fixture(72, 36, 0, 0, 2, file)) == LITRYN_OK);

    /* Untrusted; trusted; the same again; another file; the same again. */
    litryn_publishing_report graph[5];
    pass at[5];
    for (size_t i = 0; i < sizeof(graph) / sizeof(*graph); ++i)
    {
        CHECK(i != 3 || litryn_library_bank_supply_asset(
                            bank, "a.png", file, png_fixture(36, 72, 0, 0, 2, file)) == LITRYN_OK);
        CHECK(outside_graph(&f, bank, i ? drawn : NULL, length, i ? graph[i - 1].result : NULL,
                            &graph[i]));
        litryn_document_request q = document_request(&f);
        q.document.publishing = graph[i].result;
        q.text =
            (litryn_text_reuse){.locate = locate_text, .locate_user = f.authored, .chunks = system};
        pass whole;
        CHECK(pass_make(system, q, NULL, &whole) == LITRYN_OK && whole.preview.view &&
              !litryn_document_problem_count(whole.document.result));
        if (i)
        {
            q.change = (litryn_story_change){.stated = true, .numbered = true};
            q.document.semantic_last = litryn_publishing_semantics(graph[i - 1].result)->numbers;
            q.document.semantic_revision = q.revision;
        }
        CHECK(pass_make(system, q, i ? &at[i - 1] : NULL, &at[i]) == LITRYN_OK &&
              at[i].preview.view);
        const bool same = i == 2 || i == 4;
        CHECK(litryn_document_driven(at[i].document.result) == same);
        CHECK(passes_equal(&at[i], &whole));
        CHECK(litryn_driver_sequence_equal(
            litryn_content_realization_chunks(litryn_document_realization(at[i].document.result)),
            litryn_content_realization_chunks(litryn_document_realization(whole.document.result))));
        /* What the pass before showed is another text but where nothing changed. */
        CHECK(!i || passes_equal(&at[i], &at[i - 1]) == same);
        pass_drop(&whole);
    }
    for (size_t i = 0; i < sizeof(graph) / sizeof(*graph); ++i)
    {
        pass_drop(&at[i]);
        litryn_publishing_report_destroy(&graph[i]);
    }
    litryn_library_bank_destroy(bank);
    destroy(&f);
    puts("PASS a later pass takes a story's text only from a graph of the same files and Lua");
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    FILE *f = fopen(argv[1], "rb");
    if (!f)
        return 1;
    char bytes[8192];
    const size_t n = fread(bytes, 1, sizeof(bytes) - 1, f);
    const bool ok = !ferror(f) && feof(f);
    (void)fclose(f);
    if (!ok)
        return 1;
    bytes[n] = '\0';
    if (!forwarding() || !examples(bytes) || !failures() || !work_axes() || !later_passes() ||
        !graphs_of_other_files_or_lua())
        return 1;
    puts("PASS document preview: actual evaluator, detached values and component placements");
    return 0;
}
