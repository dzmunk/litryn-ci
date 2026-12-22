#include "command_fixture.h"
#include "content_assembly.h"
#include "evaluated_view.h"
#include "realization_checks.h"
#include <stdint.h>

static litryn_evaluated_limits limits(void)
{
    return (litryn_evaluated_limits){1000000, 100000, 1000000, 1000, 16000000};
}

static litryn_authored_origin whole(const fixture *f, litryn_authored_handle h)
{
    litryn_authored_node_info n;
    litryn_authored_origin o = {0};
    if (litryn_authored_result_node(f->authored, h, &n) != LITRYN_OK)
        return o;
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        if (litryn_authored_result_origin(f->authored, h, i, &o) != LITRYN_OK)
            return (litryn_authored_origin){0};
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            return o;
    }
    return (litryn_authored_origin){0};
}

static bool projection(unsigned mode)
{
    fixture f;
    CHECK(create(&f, "Before \\x{A.\n\nB.} after.\n\n\\x{X}", mode));
    const litryn_content_realize_request defaults = realization_request(NULL);
    const litryn_assembly_request a = {
        .document = {.source = f.source, .authored = f.authored, .source_id = source_id},
        .revision = litryn_source_revision(f.source),
        .source_length = litryn_source_length(f.source),
        .identity = 70,
        .calls = 10,
        .limits = defaults.limits};
    litryn_content_assembly *assembly = NULL;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &a, &assembly) == LITRYN_OK);
    litryn_command_signature *signature = NULL;
    const unsigned char nul[] = {'a', 0, 'b'};
    const litryn_command_field fields[] = {
        {.name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true},
        {.name = bytes("unused"),
         .type = LITRYN_COMMAND_STRING,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_STRING}},
        {.name = bytes("text"),
         .type = LITRYN_COMMAND_STRING,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_STRING, .as.string = {nul, sizeof(nul)}}},
        {.name = bytes("exact"),
         .type = LITRYN_COMMAND_SCALAR,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_SCALAR,
                           .as.quantity = {.kind = LITRYN_QUANTITY_SCALAR,
                                           .as.scalar = {UINT64_MAX, 1, false}}}},
        {.name = bytes("reset"),
         .type = LITRYN_COMMAND_BOOLEAN,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_BOOLEAN, .as.boolean = false}}};
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), fields, 5, command_limits(),
                                          &outcome, &signature) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    litryn_evaluated_call_input inputs[2] = {0};
    litryn_content_value *values[2] = {0};
    litryn_command_binding *bindings[2] = {0};
    const litryn_content_definition definition = {
        .name = (const unsigned char *)"x", .name_length = 1, .ordinal = 0};
    litryn_content_command commands[2] = {0};
    size_t count = 0;
    for (;;)
    {
        litryn_assembly_report report;
        CHECK(litryn_content_assembly_next(assembly, &report) == LITRYN_OK);
        if (report.outcome == LITRYN_ASSEMBLY_COMPLETE)
            break;
        CHECK(report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL && count < 2);
        litryn_command_bind_request bind = binding_request(&f, "x", signature);
        bind.invocation = report.subject;
        bind.identity = 100 + count;
        litryn_command_report bound;
        CHECK(litryn_command_bind(litryn_allocator_system(), &bind, &bound) == LITRYN_OK &&
              bound.outcome == LITRYN_COMMAND_BOUND);
        bindings[count] = bound.result;
        litryn_command_field field;
        litryn_command_input input;
        CHECK(litryn_command_binding_input(bound.result, 0, &field, &input) == LITRYN_OK);
        const litryn_content_binding body = {f.source, f.authored, input.value.as.content};
        commands[count] = (litryn_content_command){.identity = 100 + count,
                                                   .invocation = report.subject,
                                                   .whole = whole(&f, report.subject),
                                                   .name = whole(&f, report.subject),
                                                   .header = whole(&f, report.subject),
                                                   .selected = 0,
                                                   .definitions = &definition,
                                                   .definition_count = 1};
        litryn_content_generator generator = {.identity = 100 + count,
                                              .source_id = source_id,
                                              .revision = a.revision,
                                              .source_length = a.source_length};
        litryn_content_builder *builder = NULL;
        CHECK(litryn_content_builder_create(
                  litryn_allocator_system(),
                  (litryn_content_limits){16000000, 1000, 1000, 100000, 1000}, generator,
                  &builder) == LITRYN_OK);
        CHECK(litryn_content_builder_command(builder, &commands[count]) == LITRYN_OK);
        litryn_content_handle leaf;
        litryn_content_handle prefix;
        litryn_content_handle parts[2];
        litryn_content_handle root;
        litryn_content_outcome o;
        CHECK(litryn_content_authored(builder, &body, &o, &leaf) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_text(builder, (const unsigned char *)"Note: ", 6, &o, &prefix) ==
                  LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        parts[0] = prefix;
        parts[1] = leaf;
        CHECK(litryn_content_sequence(builder, parts, count == 0 ? 2 : 0, &o, &root) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_finish(builder, root, &o, &values[count]) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        litryn_content_builder_destroy(builder);
        CHECK(litryn_content_assembly_supply(assembly, values[count], bind.identity, &body, 1) ==
              LITRYN_OK);
        inputs[count] = (litryn_evaluated_call_input){
            .command = &commands[count], .binding = bound.result, .setup = generator};
        ++count;
    }
    CHECK(count == 2);
    litryn_content_realize_request realize = defaults;
    realize.assembly = assembly;
    realize.document = &a.document;
    litryn_content_realize_report realized;
    test_allocator_state scratch = {0}, lasting = {0};
    realize.text.chunks = test_allocator_make(&lasting);
    CHECK(litryn_content_realize(test_allocator_make(&scratch), &realize, &realized) == LITRYN_OK &&
          realized.outcome == LITRYN_CONTENT_REALIZED);
    CHECK(realization_text(realized.result, "Before Note: A.", "B. after."));
    litryn_evaluated_request request = {.realization = realized.result,
                                        .calls = inputs,
                                        .call_count = 2,
                                        .identity = {.publication = 123,
                                                     .evaluation = 70,
                                                     .revision = a.revision,
                                                     .source_id = source_id,
                                                     .source_length = a.source_length},
                                        .limits = limits()};
    test_allocator_state allocation = {0};
    litryn_evaluated_report result;
    CHECK(litryn_evaluated_create(test_allocator_make(&allocation), &request, &result) ==
              LITRYN_OK &&
          result.outcome == LITRYN_EVALUATED_PROJECTED);
    const size_t attempts = allocation.attempts;
    litryn_evaluated_snapshot v;
    CHECK(litryn_evaluated_get(result.view, &v) == LITRYN_OK && v.component_count == 2 &&
          v.paragraph_count == 2);
    CHECK(v.text_length == strlen("Before Note: A.B. after.") &&
          memcmp(v.text, "Before Note: A.B. after.", v.text_length) == 0);
    CHECK(v.calls[0].field_count == 5);
    CHECK(v.fields[1].input.value.as.quantity.as.scalar.numerator == UINT64_MAX);
    CHECK(v.fields[2].input.presence == LITRYN_COMMAND_DEFAULTED &&
          !v.fields[2].input.value.as.boolean);
    CHECK(v.fields[3].string.length == 3 &&
          memcmp(v.bytes + v.fields[3].string.offset, nul, 3) == 0);
    CHECK(v.fields[4].input.presence == LITRYN_COMMAND_DEFAULTED);
    CHECK(v.components[1].call == 1);
    litryn_evaluated_report invalid = {.view = result.view};
    const litryn_authored_origin original = commands[0].whole;
    commands[0].whole.length -= 1;
    CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &invalid) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          invalid.view == result.view);
    commands[0].whole = original;
    inputs[0].binding = bindings[1];
    CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &invalid) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          invalid.view == result.view);
    inputs[0].binding = bindings[0];
    request.call_count = 1;
    CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &invalid) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          invalid.view == result.view);
    request.call_count = 2;
    request.identity.publication = 124;
    litryn_evaluated_report other;
    CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &other) == LITRYN_OK &&
          other.outcome == LITRYN_EVALUATED_PROJECTED);
    litryn_evaluated_destroy(other.view);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_evaluated_report sentinel = {.view = result.view, .work = {.bytes = 999}};
        litryn_evaluated_report trial = sentinel;
        CHECK(litryn_evaluated_create(test_allocator_make(&state), &request, &trial) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(trial.view == sentinel.view && trial.work.bytes == 999 && state.live_count == 0 &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_evaluated_create(test_allocator_make(&state), &request, &trial) == LITRYN_OK &&
              trial.outcome == LITRYN_EVALUATED_PROJECTED);
        litryn_evaluated_snapshot retry;
        CHECK(litryn_evaluated_get(trial.view, &retry) == LITRYN_OK && retry.paragraph_count == 2 &&
              retry.component_count == 2);
        litryn_evaluated_destroy(trial.view);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    const size_t bytes_used = v.work.bytes;
    const size_t records = v.work.records;
    const size_t visits = v.work.visits;
    const size_t peak = v.work.peak_bytes;
    for (unsigned axis = 0; axis < 4; ++axis)
        for (unsigned offset = 0; offset < 3; ++offset)
        {
            request.limits = limits();
            size_t *cap = axis == 0   ? &request.limits.bytes
                          : axis == 1 ? &request.limits.records
                          : axis == 2 ? &request.limits.visits
                                      : &request.limits.storage_bytes;
            *cap = (axis == 0   ? bytes_used
                    : axis == 1 ? records
                    : axis == 2 ? visits
                                : peak) -
                   1 + offset;
            litryn_evaluated_report trial;
            CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &trial) ==
                  LITRYN_OK);
            CHECK(trial.outcome ==
                  (offset == 0 ? LITRYN_EVALUATED_LIMIT : LITRYN_EVALUATED_PROJECTED));
            litryn_evaluated_destroy(trial.view);
        }
    /* The view holds the typography store and the sealed text. Read
     * their records again after the realization and its inputs are gone. */
    litryn_text_itemization_view made;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized.result), &made) ==
          LITRYN_OK);
    CHECK(made.chunk_count && made.supplier_count && v.records.chunks == made.chunks &&
          v.records.suppliers == made.suppliers);
    CHECK(made.utf8_length && made.paragraph_count && v.text == made.utf8 &&
          v.paragraphs == made.paragraphs && v.records.boundaries == made.boundaries &&
          v.records.objects == made.objects && v.records.math_bytes == made.math_bytes);
    const size_t origin = made.suppliers[0].origin_base;
    size_t made_count = 0;
    const litryn_typography_context *made_contexts =
        litryn_typography_store_contexts(litryn_typography_store_of(made.typography), &made_count);
    CHECK(made_count && v.contexts == made_contexts && v.context_count == made_count);
    litryn_content_realization_destroy(realized.result);
    CHECK(scratch.live_count == 0 && !scratch.metadata_error && lasting.live_count > 0);
    litryn_content_assembly_destroy(assembly);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_destroy(values[i]);
        litryn_command_binding_destroy(bindings[i]);
    }
    litryn_command_signature_destroy(signature);
    destroy(&f);
    CHECK(litryn_evaluated_get(result.view, &v) == LITRYN_OK && v.component_count == 2 &&
          memcmp(v.text, "Before Note: A.B. after.", v.text_length) == 0);
    CHECK(v.records.chunks == made.chunks && v.records.chunk_count == made.chunk_count &&
          v.records.suppliers == made.suppliers && v.records.supplier_count == made.supplier_count);
    CHECK(v.records.utf8 == made.utf8 && v.records.paragraphs == made.paragraphs &&
          v.boundaries == made.boundaries && v.records.typography == NULL && !v.records.has_source);
    CHECK(v.records.chunks[0].chunk && v.records.chunks[0].mapping == 0 &&
          v.records.suppliers[0].origin_base == origin);
    CHECK(v.contexts == made_contexts && v.context_count == made_count);
    for (size_t i = 0; i < v.context_count; ++i)
    {
        const litryn_typography_values *held = v.contexts[i].values;
        CHECK(held->font_family.offset + held->font_family.length <= v.context_text_length &&
              held->language.offset + held->language.length <= v.context_text_length);
        CHECK(held->font_family.length == 15 &&
              !memcmp(v.context_text + held->font_family.offset, "Requested Serif", 15));
    }
    printf("preview work mode=%u bytes=%zu records=%zu visits=%zu peak=%zu allocations=%zu\n", mode,
           bytes_used, records, visits, peak, attempts);
    litryn_evaluated_destroy(result.view);
    CHECK(lasting.live_count == 0 && !lasting.metadata_error);
    CHECK(allocation.live_count == 0 && !allocation.metadata_error);
    return true;
}

static bool generated(void)
{
    litryn_content_builder *b = NULL;
    CHECK(litryn_content_builder_create(litryn_allocator_system(),
                                        (litryn_content_limits){16000000, 1000, 2000, 100000, 1000},
                                        (litryn_content_generator){.identity = 55},
                                        &b) == LITRYN_OK);
    litryn_content_outcome o;
    litryn_content_handle h;
    const unsigned char text[] = "😀é";
    CHECK(litryn_content_text(b, text, sizeof(text) - 1, &o, &h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    for (size_t depth = 0; depth < 40; ++depth)
    {
        litryn_content_handle next;
        CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STRONG, h, NULL, 0, &o, &next) ==
                  LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        h = next;
    }
    litryn_content_value *value = NULL;
    CHECK(litryn_content_finish(b, h, &o, &value) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(b);
    litryn_content_realize_request rq = realization_request(value);
    litryn_content_realize_report realized;
    CHECK(litryn_content_realize(litryn_allocator_system(), &rq, &realized) == LITRYN_OK &&
          realized.outcome == LITRYN_CONTENT_REALIZED);
    litryn_evaluated_request request = {
        .realization = realized.result, .identity = {.publication = 456}, .limits = limits()};
    litryn_evaluated_report report;
    CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_EVALUATED_PROJECTED);
    request.limits.depth = 40;
    litryn_evaluated_report limited;
    CHECK(litryn_evaluated_create(litryn_allocator_system(), &request, &limited) == LITRYN_OK &&
          limited.outcome == LITRYN_EVALUATED_LIMIT && limited.view == NULL);
    litryn_content_realization_destroy(realized.result);
    litryn_content_destroy(value);
    litryn_evaluated_snapshot view;
    CHECK(litryn_evaluated_get(report.view, &view) == LITRYN_OK &&
          view.text_length == sizeof(text) - 1 && memcmp(view.text, text, sizeof(text) - 1) == 0 &&
          view.call_count == 0);
    litryn_evaluated_destroy(report.view);
    puts("PASS generated preview: no source or VM, deep projection and scalar query boundaries");
    return true;
}

static bool retained_intervals(void)
{
    /* Insert two paragraphs, remove three, replace one and rebuild
     * independent chunks inside and outside those ranges. */
    const litryn_evaluated_run runs[] = {
        {2, 2, 2, 0, 3}, {8, 0, 6, 3, SIZE_MAX}, {10, 1, 11, 1, 4}};
    const size_t made[] = {1, 2, 3, 5, 10, 14};
    litryn_evaluated_taken taken = {
        .runs = runs, .run_count = 3, .made = made, .made_count = 6, .moved = true};
    CHECK(litryn_evaluated_ranges_fit(&taken, 15, 14));
    CHECK(!litryn_evaluated_ranges_fit(&taken, 14, 14));
    CHECK(!litryn_evaluated_ranges_fit(&taken, 11, 10));
    const size_t prior[] = {0, SIZE_MAX, SIZE_MAX, SIZE_MAX, 2,  SIZE_MAX, 4,       5,
                            9, 10,       SIZE_MAX, 12,       13, 14,       SIZE_MAX};
    const size_t candidate[] = {0, 1, SIZE_MAX, SIZE_MAX, 2, 3, 4, 5, 9, 10, 11, 12, 13, 14, 15};
    litryn_evaluated_cursor cursor = {.taken = &taken};
    for (size_t step = 1; step <= 14; step += 13)
    {
        for (size_t k = 0; k < 15; ++k)
        {
            const size_t i = k * step % 15;
            CHECK(litryn_evaluated_kept(&cursor, i) == prior[i]);
            CHECK(cursor.first <= i && i < cursor.end);
            CHECK(
                (cursor.was_first == SIZE_MAX ? SIZE_MAX : cursor.was_first + (i - cursor.first)) ==
                candidate[i]);
            if (prior[i] != SIZE_MAX)
            {
                const size_t shift = i < 2 ? 0 : i < 8 ? 3 : i < 10 ? SIZE_MAX : 4;
                CHECK(cursor.occurrences == shift);
            }
        }
    }
    const litryn_evaluated_run invalid[] = {{1, 3, 1, 3, 0}, {3, 2, 3, 2, 0}};
    taken = (litryn_evaluated_taken){.runs = invalid, .run_count = 2};
    CHECK(!litryn_evaluated_ranges_fit(&taken, 5, 5));
    const litryn_evaluated_run overflow = {1, SIZE_MAX, 1, SIZE_MAX, 0};
    taken = (litryn_evaluated_taken){.runs = &overflow, .run_count = 1};
    CHECK(!litryn_evaluated_ranges_fit(&taken, 5, 5));
    taken = (litryn_evaluated_taken){0};
    cursor = (litryn_evaluated_cursor){.taken = &taken};
    CHECK(litryn_evaluated_ranges_fit(&taken, 0, 0) && litryn_evaluated_kept(&cursor, 0) == 0 &&
          !cursor.occurrences);
    return true;
}

int main(void)
{
    if (!retained_intervals() || !generated() || !projection(0) || !projection(1) || !projection(2))
        return 1;
    puts("PASS evaluated view: detached assembly, coverage, fields, freshness, budgets and "
         "allocation retry");
    return 0;
}
