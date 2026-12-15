#include "command_fixture.h"
#include "content_assembly.h"
#include "realization_checks.h"
#include <stdint.h>

#include "binding_order_checks.h"
#include "preamble_checks.h"

static litryn_assembly_request assembly_request(const fixture *f)
{
    const litryn_content_realize_request defaults = realization_request(NULL);
    return (litryn_assembly_request){
        .document = {.source = f->source, .authored = f->authored, .source_id = source_id},
        .revision = litryn_source_revision(f->source),
        .source_length = litryn_source_length(f->source),
        .identity = 913,
        .calls = 100,
        .limits = defaults.limits};
}

static bool assembled(const char *source, const char *first, const char *second, unsigned mode)
{
    fixture f;
    CHECK(create(&f, source, mode == 3 ? 2 : mode));
    CHECK(preamble_source(&f, source, mode));
    litryn_assembly_request request = assembly_request(&f);
    litryn_content_assembly *assembly = NULL;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &request, &assembly) ==
          LITRYN_OK);
    litryn_content_value *values[16] = {0};
    litryn_command_binding *bound[16] = {0};
    size_t count = 0;
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome;
    const litryn_command_field field = {
        .name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true};
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, command_limits(),
                                          &outcome, &signature) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    litryn_assembly_report report;
    for (;;)
    {
        const litryn_result status = litryn_content_assembly_next(assembly, &report);
        if (status != LITRYN_OK || (report.outcome != LITRYN_ASSEMBLY_COMPLETE &&
                                    report.outcome != LITRYN_ASSEMBLY_NEEDS_CALL))
            fprintf(stderr, "assembly source=%s status=%d outcome=%d subject=%u\n", source, status,
                    report.outcome, report.subject.index);
        CHECK(status == LITRYN_OK);
        if (report.outcome == LITRYN_ASSEMBLY_COMPLETE)
            break;
        CHECK(report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL && count < 16);
        litryn_command_bind_request q = binding_request(&f, "b", signature);
        q.invocation = report.subject;
        q.identity = 100 + count;
        litryn_command_report binding;
        CHECK(litryn_command_bind(litryn_allocator_system(), &q, &binding) == LITRYN_OK &&
              binding.outcome == LITRYN_COMMAND_BOUND);
        bound[count] = binding.result;
        litryn_command_input input;
        litryn_command_field descriptor;
        CHECK(litryn_command_binding_input(binding.result, 0, &descriptor, &input) == LITRYN_OK);
        const litryn_content_binding body = {
            .source = f.source, .authored = f.authored, .reference = input.value.as.content};
        litryn_content_builder *builder;
        const litryn_content_limits limits = {16000000, 1000, 1000, 100000, 1000};
        CHECK(litryn_content_builder_create(litryn_allocator_system(), limits,
                                            (litryn_content_generator){.identity = q.identity},
                                            &builder) == LITRYN_OK);
        litryn_content_handle leaf;
        litryn_content_handle root;
        litryn_content_outcome o;
        CHECK(litryn_content_authored(builder, &body, &o, &leaf) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_presentation(builder, LITRYN_CONTENT_STRONG, leaf, NULL, 0, &o,
                                          &root) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_finish(builder, root, &o, &values[count]) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        litryn_content_builder_destroy(builder);
        CHECK(litryn_content_assembly_supply(assembly, values[count], q.identity, &body, 1) ==
              LITRYN_OK);
        ++count;
    }
    litryn_content_realize_request realize = realization_request(NULL);
    realize.assembly = assembly;
    realize.document = &request.document;
    litryn_content_realize_report realized;
    CHECK(litryn_content_realize(litryn_allocator_system(), &realize, &realized) == LITRYN_OK);
    if (realized.outcome != LITRYN_CONTENT_REALIZED)
        fprintf(stderr, "realization source=%s outcome=%d type=%d subject=%u\n", source,
                realized.outcome, realized.typography_outcome, realized.authored_subject.index);
    CHECK(realized.outcome == LITRYN_CONTENT_REALIZED);
    CHECK(realization_text(realized.result, first, second));
    CHECK(preamble_mappings(realized.result, source));
    litryn_content_assembly_destroy(assembly);
    litryn_command_signature_destroy(signature);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_destroy(values[i]);
        litryn_command_binding_destroy(bound[i]);
    }
    destroy(&f);
    CHECK(realization_text(realized.result, first, second));
    litryn_content_realization_destroy(realized.result);
    return true;
}

static bool flow(void)
{
    const struct
    {
        const char *source, *first, *second;
    } cases[] = {
        {"Before\n\\b{important words}\nafter.", "Before important words after.", NULL},
        {"Before \\b{A.\n\nB.} after.", "Before A.", "B. after."},
        {"a \\b{ b} c", "a b c", NULL},
        {"Before\n\\lua{}\nafter.", "Before after.", NULL},
        {"Before\n\n\\lua{}\n\nafter.", "Before", "after."},
        {"\\b{A}\n\n\\b{B}", "A", "B"},
        {"\\b{\\b{A}}", "A", NULL},
        {"Before\r\n\\b{words}\r\nafter.", "Before words after.", NULL},
        {"Before\r\\b{words}\rafter.", "Before words after.", NULL},
        {"Before\n--\n--\n-- note\n--\n\\b{words}\nafter.", "Before words after.", NULL},
        {"Before\n\\b{words}\n-- note\n--\n--\nafter.", "Before words after.", NULL},
        {"\\style(basic, font-size: 12pt)\n\\document(style: basic)\nBefore\n\\b{words}\nafter.",
         "Before words after.", NULL},
        {"a \\strong{ b} c", "a b c", NULL},
        {"\\strong{A.}\n\n\\strong{B.}", "A.", "B."},
        {"\\format{A.}\n\n\\format{B.}", "A.", "B."},
        {"\\lua{}", "", NULL},
        {"", "", NULL},
        {"Text.", "Text.", NULL},
        {"\nText.", "Text.", NULL},
        {" \t-- comment\r\nText.", "Text.", NULL},
        {" \xef\xbb\xbf"
         "Text.",
         "\xef\xbb\xbf"
         "Text.",
         NULL},
        {"\\b{\xef\xbb\xbf"
         "Text.}",
         "\xef\xbb\xbf"
         "Text.",
         NULL}};

    for (unsigned mode = 0; mode < 4; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
            for (unsigned bom = 0; bom < 2; ++bom)
            {
                char source[4096];
                CHECK(snprintf(source, sizeof(source), "%s%s", bom ? "\xef\xbb\xbf" : "",
                               cases[i].source) > 0 ||
                      cases[i].source[0] == '\0');
                CHECK(assembled(source, cases[i].first, cases[i].second, mode));
            }
    puts("PASS native document assembly: source boundaries, independent call namespaces, nested "
         "calls, BOM-only/preamble/interior data, exact offsets, LF/CRLF/CR and "
         "canonical/reusable/fragmented/compacted storage");
    return true;
}

static bool preamble_admission(void)
{
    const char *invalid[] = {"\xef", "\xef\xbb", "\xef\xbbX"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < 3; ++i)
        {
            fixture f;
            CHECK(create(&f, invalid[i], mode));
            litryn_assembly_request q = assembly_request(&f);
            litryn_content_assembly *a;
            litryn_assembly_report report;
            CHECK(litryn_content_assembly_create(litryn_allocator_system(), &q, &a) == LITRYN_OK &&
                  litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                  report.outcome == LITRYN_ASSEMBLY_COMPLETE);
            litryn_content_realize_request r = realization_request(NULL);
            r.assembly = a;
            r.document = &q.document;
            litryn_content_realize_report result;
            /* A partial byte order mark is bytes no UTF-8 holds: it realizes, one U+FFFD standing
             * in for its run (LANGUAGE "Problems and their stand-ins"). */
            CHECK(litryn_content_realize(litryn_allocator_system(), &r, &result) == LITRYN_OK &&
                  result.outcome == LITRYN_CONTENT_REALIZED && result.result != NULL);
            litryn_content_realization_destroy(result.result);
            litryn_content_assembly_destroy(a);
            destroy(&f);
        }
    for (size_t limit = 2; limit <= 4; ++limit)
    {
        fixture f;
        CHECK(create(&f, "\xef\xbb\xbf", 2));
        litryn_assembly_request q = assembly_request(&f);
        q.limits.inspected_bytes = limit;
        litryn_content_assembly *a;
        litryn_assembly_report report;
        CHECK(litryn_content_assembly_create(litryn_allocator_system(), &q, &a) == LITRYN_OK &&
              litryn_content_assembly_next(a, &report) == LITRYN_OK);
        CHECK(limit == 2
                  ? report.outcome == LITRYN_ASSEMBLY_LIMIT &&
                        report.limit == LITRYN_FLOW_LIMIT_BYTES && report.work.preamble_bytes == 0
                  : report.outcome == LITRYN_ASSEMBLY_COMPLETE && report.work.preamble_bytes == 3);
        litryn_content_assembly_destroy(a);
        destroy(&f);
    }
    CHECK(assembled("\xef\xbb\xbeX", "\xef\xbb\xbeX", NULL, 2));
    puts("PASS native preamble admission: partial bytes realize as text, three-byte "
         "quota before inspection, non-BOM Unicode retained");
    return true;
}

static bool safety(void)
{
    fixture f;
    CHECK(create(&f, "Before \\b{X} after.", 2));
    litryn_assembly_request r = assembly_request(&f);
    litryn_content_assembly *a = NULL;
    litryn_assembly_report report;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL);
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    litryn_content_binding binding = {.source = f.source,
                                      .authored = f.authored,
                                      .reference = {.source_id = source_id,
                                                    .revision = r.revision,
                                                    .source_length = r.source_length,
                                                    .content = root,
                                                    .identity = 1,
                                                    .version = 1}};
    litryn_content_builder *builder = NULL;
    const litryn_content_limits limits = {1000000, 100, 100, 1000, 100};
    CHECK(litryn_content_builder_create(litryn_allocator_system(), limits,
                                        (litryn_content_generator){0}, &builder) == LITRYN_OK);
    litryn_content_handle h;
    litryn_content_outcome o;
    litryn_content_value *value = NULL;
    CHECK(litryn_content_authored(builder, &binding, &o, &h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(builder, h, &o, &value) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(builder);
    CHECK(litryn_content_assembly_supply(a, value, 1, &binding, 1) == LITRYN_OK);
    CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_CYCLE);
    litryn_content_assembly_destroy(a);
    litryn_content_destroy(value);
    destroy(&f);

    CHECK(create(&f, "Before\n-- comment\n--\n--\n\\strong{A.}\n\n\\strong{B.} after.", 2));
    r = assembly_request(&f);
    test_allocator_state state = {0};
    CHECK(litryn_content_assembly_create(test_allocator_make(&state), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_COMPLETE);
    const size_t attempts = state.attempts;
    litryn_content_assembly_destroy(a);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        a = (void *)(uintptr_t)1;
        litryn_result status = litryn_content_assembly_create(test_allocator_make(&state), &r, &a);
        if (status == LITRYN_OK)
        {
            litryn_assembly_report sentinel = {.outcome = LITRYN_ASSEMBLY_CYCLE};
            litryn_assembly_report out = sentinel;
            status = litryn_content_assembly_next(a, &out);
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY &&
                  memcmp(&out, &sentinel, sizeof(out)) == 0);
            litryn_content_assembly_destroy(a);
        }
        else
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && a == (void *)(uintptr_t)1);
        CHECK(state.live_count == 0 && !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_content_assembly_create(test_allocator_make(&state), &r, &a) == LITRYN_OK &&
              litryn_content_assembly_next(a, &report) == LITRYN_OK &&
              report.outcome == LITRYN_ASSEMBLY_COMPLETE);
        litryn_content_assembly_destroy(a);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    r.limits.visits = 1;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_LIMIT && report.limit == LITRYN_FLOW_LIMIT_VISITS);
    litryn_content_assembly_destroy(a);
    destroy(&f);
    puts("PASS native assembly safety: active-cycle refusal, visit admission, allocation "
         "rollback/retry");
    return true;
}

int main(void)
{
    if (!binding_order(true) || !preamble_admission() || !flow() || !safety())
        return 1;
    return 0;
}
