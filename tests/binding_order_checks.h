#ifndef LITRYN_BINDING_ORDER_CHECKS_H
#define LITRYN_BINDING_ORDER_CHECKS_H
#include "answered_call.h"

/* Shared production-path witness; both fixtures expose the same checked source. A call takes one
 * body, so the bound Content items are the bodies of the `\format` scopes in that body's
 * paragraph, which are native and no calls of their own. The value answers call `number`. */
static bool binding_value(fixture *f, litryn_authored_handle call, size_t count, size_t number,
                          litryn_content_binding *bindings, litryn_content_value **value)
{
    const size_t tag = number + 1;
    answered_call x;
    litryn_content_builder *b = NULL;
    const litryn_content_limits limits = {16000000, 4000, 4000, 10000, 100};
    const litryn_content_document_context document = {
        .source = f->source, .authored = f->authored, .source_id = source_id};
    CHECK(answer_begin(&document, number, call, &x) && answer_builder(&x, limits, &b));
    litryn_content_handle children[1000];
    litryn_content_handle root;
    litryn_content_outcome outcome;
    litryn_authored_entry body;
    litryn_authored_handle paragraph;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f->authored, call, &info) == LITRYN_OK &&
          info.entry_count == 1);
    CHECK(litryn_authored_result_entry(f->authored, call, 0, &body) == LITRYN_OK &&
          body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
    CHECK(litryn_authored_result_child(f->authored, body.target, 0, &paragraph) == LITRYN_OK &&
          litryn_authored_result_node(f->authored, paragraph, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_PARAGRAPH && info.child_count == count);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_handle item;
        litryn_authored_handle scope;
        litryn_authored_entry scope_body;
        CHECK(litryn_authored_result_child(f->authored, paragraph, i, &scope) == LITRYN_OK &&
              litryn_authored_result_entry(f->authored, scope, 0, &scope_body) == LITRYN_OK &&
              scope_body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
        item = scope_body.target;
        CHECK(litryn_authored_result_node(f->authored, item, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_CONTENT);
        bindings[i] =
            (litryn_content_binding){.source = f->source,
                                     .authored = f->authored,
                                     .reference = {.input_ordinal = i + 1 == count ? SIZE_MAX : i,
                                                   .identity = tag,
                                                   .version = i + 1,
                                                   .source_id = source_id,
                                                   .revision = litryn_source_revision(f->source),
                                                   .source_length = litryn_source_length(f->source),
                                                   .content = item}};
        CHECK(litryn_content_authored(b, &bindings[i], &outcome, &children[i]) == LITRYN_OK &&
              outcome == LITRYN_CONTENT_BUILT);
    }
    CHECK(litryn_content_sequence(b, children, count, &outcome, &root) == LITRYN_OK &&
          outcome == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(b, root, &outcome, value) == LITRYN_OK &&
          outcome == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(b);
    return true;
}

static bool same_binding(litryn_content_reference a, litryn_content_reference b)
{
    return a.input_ordinal == b.input_ordinal && a.identity == b.identity &&
           a.version == b.version && litryn_authored_handle_equal(a.content, b.content);
}

static bool binding_suppliers(const litryn_content_realization *r,
                              const litryn_content_binding *expected, size_t count)
{
    size_t found = 0;
    litryn_content_cursor at = {0};
    for (size_t i = 0; i < litryn_content_realization_occurrence_count(r); ++i)
    {
        litryn_content_occurrence occurrence;
        CHECK(litryn_content_realization_occurrence(r, &at, i, &occurrence) == LITRYN_OK);
        if (!occurrence.has_reference || occurrence.owner.domain != LITRYN_FLOW_GENERATED)
            continue;
        CHECK(found < count && same_binding(occurrence.reference, expected[found].reference));
        ++found;
    }
    CHECK(found == count);
    return true;
}

/* The same of an assembly's walk: where a value names each of them, its own node comes next. */
static bool walked_suppliers(const litryn_content_assembly *a,
                             const litryn_content_binding *expected, size_t count)
{
    size_t found = 0;
    for (size_t i = 0; i < litryn_content_assembly_event_count(a); ++i)
    {
        litryn_assembly_event e;
        CHECK(litryn_content_assembly_event(a, i, &e) == LITRYN_OK);
        if (e.kind != LITRYN_ASSEMBLY_ENTER || !e.authored || !e.has_reference ||
            !litryn_authored_handle_equal(e.node, e.reference.content))
            continue;
        CHECK(found < count && same_binding(e.reference, expected[found].reference) &&
              e.reference_call + 1 == e.reference.identity);
        ++found;
    }
    CHECK(found == count);
    return true;
}

/* The call an assembly asks for answered with a value, its bindings in this order. */
static litryn_result supplied(litryn_content_assembly *a, const litryn_content_value *value,
                              const litryn_content_binding *bindings, size_t count)
{
    const litryn_assembly_answer answer = answer_of(value, bindings, count);
    return litryn_content_assembly_supply(a, &answer);
}

static bool binding_order(bool use_assembly)
{
    const size_t counts[] = {1, 64, 1000};
    for (size_t ci = 0; ci < 3; ++ci)
    {
        const size_t count = counts[ci];
        char source[28064];
        char expected[2][6001];
        size_t length = 0;
        for (size_t call = 0; call < 2; ++call)
        {
            memcpy(source + length, "\\x{", 3);
            length += 3;
            for (size_t i = 0; i < count; ++i)
            {
                const int n = snprintf(source + length, sizeof(source) - length,
                                       "\\format{%c%04zu}", call == 0 ? 'A' : 'B', i);
                CHECK(n == 14);
                length += (size_t)n;
                CHECK(snprintf(expected[call] + i * 5, sizeof(expected[call]) - i * 5, "%c%04zu",
                               call == 0 ? 'A' : 'B', i) == 5);
            }
            memcpy(source + length, "}\n\n", 3);
            length += 3;
        }
        source[length] = '\0';
        fixture f;
        CHECK(create(&f, source, ci == 2 ? 0 : (unsigned)ci));
        litryn_content_realize_request rr = realization_request(NULL);
        litryn_assembly_request ar = {
            .document = {.source = f.source, .authored = f.authored, .source_id = source_id},
            .revision = litryn_source_revision(f.source),
            .identity = 43,
            .source_length = length,
            .calls = 2,
            .limits = rr.limits};
        litryn_content_assembly *a;
        litryn_assembly_report report;
        litryn_content_value *values[2] = {0};
        litryn_content_binding original[2000];
        litryn_content_binding ordered[1000];
        CHECK(litryn_content_assembly_create(litryn_allocator_system(), &ar, &a) == LITRYN_OK);
        for (size_t call = 0; call < 2; ++call)
        {
            CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                  report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL);
            CHECK(binding_value(&f, report.subject, count, call, original + call * count,
                                &values[call]));
            CHECK(supplied(a, values[call], original + call * count, count) == LITRYN_OK);
        }
        CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
              report.outcome == LITRYN_ASSEMBLY_COMPLETE);
        litryn_content_assembly_destroy(a);
        litryn_content_realization *prior = NULL;
        size_t assembly_peak = 0;
        for (unsigned order = 0; order < 3; ++order)
        {
            if (use_assembly)
                CHECK(litryn_content_assembly_create(litryn_allocator_system(), &ar, &a) ==
                      LITRYN_OK);
            for (size_t call = 0; call < (use_assembly ? 2u : 1u); ++call)
            {
                for (size_t i = 0; i < count; ++i)
                {
                    size_t index = order == 0 ? i : order == 1 ? count - 1 - i : (i * 37) % count;
                    ordered[i] = original[call * count + index];
                }
                if (use_assembly)
                {
                    CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                          report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL);
                    if (count > 1)
                    {
                        const litryn_content_binding saved = ordered[1];
                        ordered[1] = ordered[0];
                        CHECK(supplied(a, values[call], ordered, count) ==
                              LITRYN_ERROR_INVALID_ARGUMENT);
                        litryn_assembly_call entry;
                        CHECK(litryn_content_assembly_call(a, call, &entry) == LITRYN_OK &&
                              entry.value == NULL);
                        ordered[1] = saved;
                    }
                    CHECK(supplied(a, values[call], ordered, count) == LITRYN_OK);
                }
            }
            if (use_assembly)
            {
                CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                      report.outcome == LITRYN_ASSEMBLY_COMPLETE &&
                      walked_suppliers(a, original, count * 2));
                assembly_peak = report.work.peak_bytes;
                /* No call read these: a text shows through a call only what it read. */
                rr.assembly = a;
                rr.document = &ar.document;
                const litryn_content_realize_report sentinel = {
                    .outcome = LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT};
                litryn_content_realize_report out = sentinel;
                CHECK(litryn_content_realize(litryn_allocator_system(), &rr, &out) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      memcmp(&sentinel, &out, sizeof(out)) == 0);
                litryn_content_assembly_destroy(a);
            }
            else
            {
                rr.value = values[0];
                rr.root = litryn_content_root(values[0]);
                rr.bindings = ordered;
                rr.binding_count = count;
                litryn_content_realize_report result;
                CHECK(litryn_content_realize(litryn_allocator_system(), &rr, &result) ==
                          LITRYN_OK &&
                      result.outcome == LITRYN_CONTENT_REALIZED);
                CHECK(realization_text(result.result, expected[0], NULL));
                CHECK(binding_suppliers(result.result, original, count));
                litryn_content_realization_destroy(prior);
                prior = result.result;
            }
            char retained[sizeof(source)];
            CHECK(litryn_source_copy(f.source, ar.revision, 0, length, retained) == LITRYN_OK &&
                  memcmp(retained, source, length) == 0);
        }
        /* Large normalization stays inside caller storage and failure policy. */
        if (count == 64)
        {
            for (int delta = -1; use_assembly && delta <= 1; ++delta)
            {
                ar.limits.storage_bytes = assembly_peak - 1 + (size_t)(delta + 1);
                CHECK(litryn_content_assembly_create(litryn_allocator_system(), &ar, &a) ==
                      LITRYN_OK);
                for (size_t call = 0; call < 2; ++call)
                {
                    CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK);
                    if (report.outcome != LITRYN_ASSEMBLY_NEEDS_CALL)
                        break;
                    CHECK(supplied(a, values[call], original + call * count, count) == LITRYN_OK);
                }
                CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK);
                CHECK(delta < 0 ? report.outcome == LITRYN_ASSEMBLY_LIMIT &&
                                      report.limit == LITRYN_FLOW_LIMIT_STORAGE
                                : report.outcome == LITRYN_ASSEMBLY_COMPLETE);
                litryn_content_assembly_destroy(a);
            }
            ar.limits = realization_request(NULL).limits;
            if (!use_assembly)
            {
                const litryn_content_binding saved = ordered[1];
                ordered[1] = ordered[0];
                litryn_content_realize_report sentinel = {
                    .outcome = LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT};
                litryn_content_realize_report out = sentinel;
                CHECK(litryn_content_realize(litryn_allocator_system(), &rr, &out) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      memcmp(&sentinel, &out, sizeof(out)) == 0);
                ordered[1] = saved;
            }
            test_allocator_state state = {0};
            if (use_assembly)
            {
                CHECK(litryn_content_assembly_create(test_allocator_make(&state), &ar, &a) ==
                          LITRYN_OK &&
                      litryn_content_assembly_next(a, &report) == LITRYN_OK);
                state.fail_on_attempt = state.attempts + 1;
                CHECK(supplied(a, values[0], original, count) == LITRYN_ERROR_OUT_OF_MEMORY);
                litryn_assembly_call entry;
                CHECK(litryn_content_assembly_call(a, 0, &entry) == LITRYN_OK &&
                      entry.value == NULL);
                litryn_content_assembly_destroy(a);
                CHECK(state.live_count == 0 && !state.metadata_error);
                state.fail_on_attempt = 0;
                CHECK(litryn_content_assembly_create(test_allocator_make(&state), &ar, &a) ==
                      LITRYN_OK);
                for (size_t call = 0; call < 2; ++call)
                {
                    CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                          report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL);
                    CHECK(supplied(a, values[call], original + call * count, count) == LITRYN_OK);
                }
                CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                      report.outcome == LITRYN_ASSEMBLY_COMPLETE &&
                      walked_suppliers(a, original, count * 2));
                litryn_content_assembly_destroy(a);
            }
            else
            {
                litryn_content_realize_report out;
                CHECK(litryn_content_realize(test_allocator_make(&state), &rr, &out) == LITRYN_OK &&
                      out.outcome == LITRYN_CONTENT_REALIZED);
                const size_t attempts = state.attempts;
                const size_t peak = out.work.peak_bytes;
                litryn_content_realization_destroy(out.result);
                for (int delta = -1; delta <= 1; ++delta)
                {
                    rr.limits.storage_bytes = peak - 1 + (size_t)(delta + 1);
                    CHECK(litryn_content_realize(litryn_allocator_system(), &rr, &out) ==
                          LITRYN_OK);
                    CHECK(delta < 0 ? out.outcome == LITRYN_CONTENT_REALIZE_LIMIT &&
                                          out.limit == LITRYN_FLOW_LIMIT_STORAGE
                                    : out.outcome == LITRYN_CONTENT_REALIZED);
                    litryn_content_realization_destroy(out.result);
                }
                rr.limits = realization_request(NULL).limits;
                for (size_t fail = 1; fail <= attempts; ++fail)
                {
                    state = (test_allocator_state){.fail_on_attempt = fail};
                    const litryn_content_realize_report sentinel = {
                        .outcome = LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT};
                    out = sentinel;
                    CHECK(litryn_content_realize(test_allocator_make(&state), &rr, &out) ==
                              LITRYN_ERROR_OUT_OF_MEMORY &&
                          memcmp(&out, &sentinel, sizeof(out)) == 0);
                    CHECK(state.live_count == 0 && !state.metadata_error);
                }
                state.fail_on_attempt = 0;
                CHECK(litryn_content_realize(test_allocator_make(&state), &rr, &out) == LITRYN_OK &&
                      out.outcome == LITRYN_CONTENT_REALIZED &&
                      binding_suppliers(out.result, original, count));
                litryn_content_realization_destroy(out.result);
            }
            CHECK(state.live_count == 0 && !state.metadata_error);
        }
        CHECK(use_assembly || realization_text(prior, expected[0], NULL));
        litryn_content_realization_destroy(prior);
        for (size_t i = 0; i < 2; ++i)
            litryn_content_destroy(values[i]);
        destroy(&f);
    }
    puts("PASS binding normalization: 1/64/1000 sorted/reversed/permuted, extreme/duplicate "
         "ordinals, exact suppliers, quotas and rollback");
    return true;
}
#endif
