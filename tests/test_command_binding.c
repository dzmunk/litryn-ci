#include "authored_value.h"
#include "command_fixture.h"
#include "command_names.h"
#include <stdint.h>

static bool binding_cases(void)
{
    /* One ordered Content input is the body; a call takes at most one body (LANGUAGE §12). */
    litryn_command_field fields[] = {
        {.name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true},
        {.name = bytes("separator"),
         .type = LITRYN_COMMAND_STRING,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_STRING, .as.string = bytes(" versus ")}}};
    litryn_command_signature *s = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), fields, 2, command_limits(),
                                          &outcome, &s) == LITRYN_OK);
    CHECK(outcome == LITRYN_COMMAND_BOUND);

    const struct
    {
        const char *source;
        litryn_command_outcome outcome;
    } cases[] = {
        {"\\versus{A}", LITRYN_COMMAND_BOUND},
        {"\\versus{A\n\nB}", LITRYN_COMMAND_BOUND},
        {"\\versus(separator: \" / \"){A}", LITRYN_COMMAND_BOUND},
        {"\\versus(separator: \"x\\u{0}\\u{1f642}\"){}", LITRYN_COMMAND_BOUND},
        {"\\versus{\\unknown(x: )}", LITRYN_COMMAND_BOUND},
        /* A later group is the surrounding text's, never a second input. */
        {"\\versus{A}{\\unknown(x: )}", LITRYN_COMMAND_BOUND},
        {"\\versus{A}{B}{C}", LITRYN_COMMAND_BOUND},
        /* A body left open closes where its text ends (LANGUAGE "Problems and their stand-ins"). */
        {"\\versus{\\unknown(x: )", LITRYN_COMMAND_BOUND},
        {"\\versus(separator: \"x\"{A}", LITRYN_COMMAND_INVALID_INVOCATION},
        {"\\versus", LITRYN_COMMAND_INPUT_COUNT},
        {"\\versus(body: {A})", LITRYN_COMMAND_UNKNOWN_INPUT},
        {"\\versus(left: \"A\"){B}", LITRYN_COMMAND_UNKNOWN_INPUT},
        {"\\versus(\"x\"){A}", LITRYN_COMMAND_POSITIONAL_INPUT},
        {"\\versus(separator: false){A}", LITRYN_COMMAND_TYPE_ERROR},
        {"\\versus(separator: none){A}", LITRYN_COMMAND_TYPE_ERROR},
        {"\\versus(separator: en-US){A}", LITRYN_COMMAND_UNSUPPORTED_VALUE},
        {"\\versus(separator: \\lua{while true do end}){A}", LITRYN_COMMAND_UNSUPPORTED_VALUE},
        {"\\versus(separator: \"x\", separator: \"y\"){A}", LITRYN_COMMAND_DUPLICATE_INPUT},
        {"\\versus\n\n{A}", LITRYN_COMMAND_INPUT_COUNT},
        {"\\versus ()\n-- [gap] \n {A\n\nB} {C}", LITRYN_COMMAND_INPUT_COUNT},
        {"\\versus {A}", LITRYN_COMMAND_BOUND},
        {"\\versus(separator: \"x\"", LITRYN_COMMAND_INVALID_INVOCATION},
        /* Mid-line -- is prose: the call has no attached inputs. */
        {"\\versus () --[[gap]]\n {A\n\nB} {C}", LITRYN_COMMAND_INPUT_COUNT}};

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_command_bind_request r = binding_request(&f, "versus", s);
            litryn_command_report report;
            CHECK(litryn_command_bind(litryn_allocator_system(), &r, &report) == LITRYN_OK);
            if (report.outcome != cases[i].outcome)
                fprintf(stderr, "case %zu outcome %d expected %d\n", i, report.outcome,
                        cases[i].outcome);
            CHECK(report.outcome == cases[i].outcome);
            if (report.result)
            {
                litryn_command_field field;
                litryn_command_input input;
                CHECK(litryn_command_binding_count(report.result) == 2);
                CHECK(litryn_command_binding_input(report.result, 0, &field, &input) == LITRYN_OK);
                CHECK(field.ordered && input.presence == LITRYN_COMMAND_SUPPLIED &&
                      input.value.as.content.input_ordinal == 0);
                CHECK(input.value.as.content.identity == 871 &&
                      input.value.as.content.version == 3);
                litryn_authored_node_info info;
                CHECK(litryn_authored_result_node(f.authored, input.value.as.content.content,
                                                  &info) == LITRYN_OK &&
                      info.kind == LITRYN_AUTHORED_CONTENT);
                CHECK(litryn_command_binding_input(report.result, 1, &field, &input) == LITRYN_OK &&
                      memcmp(field.name.data, "separator", 9) == 0);
                if (i < 2)
                    CHECK(input.presence == LITRYN_COMMAND_DEFAULTED &&
                          input.value.as.string.length == 8 &&
                          memcmp(input.value.as.string.data, " versus ", 8) == 0);
                if (i == 3)
                    CHECK(input.value.as.string.length == 6 &&
                          input.value.as.string.data[0] == 'x' &&
                          input.value.as.string.data[1] == 0);
            }
            litryn_command_binding_destroy(report.result);
            destroy(&f);
        }
    litryn_command_signature_destroy(s);

    /* A second ordered Content input has no source spelling: {B} is a sibling, not an input. */
    const litryn_command_field pair[] = {
        {.name = bytes("left"), .type = LITRYN_COMMAND_CONTENT, .ordered = true},
        {.name = bytes("right"), .type = LITRYN_COMMAND_CONTENT, .ordered = true}};
    CHECK(litryn_command_signature_create(litryn_allocator_system(), pair, 2, command_limits(),
                                          &outcome, &s) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    const char *unbound[] = {"\\versus{A}{B}", "\\versus{A}{B}{C}"};
    for (size_t i = 0; i < 2; ++i)
    {
        fixture f;
        CHECK(create(&f, unbound[i], 0));
        litryn_command_bind_request r = binding_request(&f, "versus", s);
        litryn_command_report report;
        CHECK(litryn_command_bind(litryn_allocator_system(), &r, &report) == LITRYN_OK &&
              report.outcome == LITRYN_COMMAND_INPUT_COUNT && report.result == NULL);
        destroy(&f);
    }
    litryn_command_signature_destroy(s);
    puts("PASS command binding: ordered/named/default/empty/opaque/refusal canonical reusable "
         "fragmented");
    return true;
}

static bool exact_values(void)
{
    litryn_command_field fields[] = {{.name = bytes("size"), .type = LITRYN_COMMAND_LENGTH},
                                     {.name = bytes("coefficient"), .type = LITRYN_COMMAND_SCALAR},
                                     {.name = bytes("enabled"), .type = LITRYN_COMMAND_BOOLEAN}};
    litryn_command_signature *s = NULL;
    litryn_command_outcome o;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), fields, 3, command_limits(),
                                          &o, &s) == LITRYN_OK &&
          o == LITRYN_COMMAND_BOUND);
    fixture f;
    CHECK(create(&f, "\\example(size: 6pt + 0.5em, enabled: false, coefficient: 0.1)", 0));
    litryn_command_bind_request r = binding_request(&f, "example", s);
    litryn_command_report report;
    CHECK(litryn_command_bind(litryn_allocator_system(), &r, &report) == LITRYN_OK &&
          report.outcome == LITRYN_COMMAND_BOUND);
    litryn_command_input v;
    litryn_command_field field;
    CHECK(litryn_command_binding_input(report.result, 0, &field, &v) == LITRYN_OK);
    CHECK(v.value.as.quantity.kind == LITRYN_QUANTITY_SCALAR &&
          v.value.as.quantity.as.scalar.numerator == 1 &&
          v.value.as.quantity.as.scalar.denominator == 10);
    CHECK(litryn_command_binding_input(report.result, 1, &field, &v) == LITRYN_OK &&
          !v.value.as.boolean);
    CHECK(litryn_command_binding_input(report.result, 2, &field, &v) == LITRYN_OK);
    CHECK(v.value.as.quantity.as.length.absolute.numerator == 1 &&
          v.value.as.quantity.as.length.absolute.denominator == 12);
    CHECK(v.value.as.quantity.as.length.em.numerator == 1 &&
          v.value.as.quantity.as.length.em.denominator == 2);
    litryn_command_binding_destroy(report.result);
    litryn_command_signature_destroy(s);
    destroy(&f);
    puts("PASS command exact source quantities and explicit false");
    return true;
}

static bool failures(void)
{
    litryn_command_field field = {
        .name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true};
    litryn_command_signature *s = NULL;
    litryn_command_outcome o;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, command_limits(),
                                          &o, &s) == LITRYN_OK &&
          o == LITRYN_COMMAND_BOUND);
    fixture f;
    CHECK(create(&f, "\\x{Text}", 0));
    litryn_command_bind_request r = binding_request(&f, "x", s);
    test_allocator_state state = {0};
    litryn_command_report result;
    CHECK(litryn_command_bind(test_allocator_make(&state), &r, &result) == LITRYN_OK &&
          result.outcome == LITRYN_COMMAND_BOUND);
    const size_t attempts = state.attempts;
    litryn_command_binding_destroy(result.result);
    CHECK(state.live_count == 0);
    for (size_t i = 1; i <= attempts; ++i)
    {
        state = (test_allocator_state){.fail_on_attempt = i};
        litryn_command_report sentinel;
        memset(&sentinel, 0x51, sizeof(sentinel));
        result = sentinel;
        CHECK(litryn_command_bind(test_allocator_make(&state), &r, &result) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&result, &sentinel, sizeof(result)) == 0 && state.live_count == 0 &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_command_bind(test_allocator_make(&state), &r, &result) == LITRYN_OK &&
              result.outcome == LITRYN_COMMAND_BOUND);
        litryn_command_binding_destroy(result.result);
        CHECK(state.live_count == 0);
    }
    litryn_command_signature_destroy(s);
    destroy(&f);
    printf("PASS command allocator failures and semantic retries: %zu attempts\n", attempts);
    return true;
}

static bool signatures(void)
{
    const char *bad_names[] = {"", "x.y", "x--y", "0bad", "bad name"};
    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); ++i)
    {
        litryn_command_field f = {.name = bytes(bad_names[i]), .type = LITRYN_COMMAND_STRING};
        litryn_command_signature *out = (litryn_command_signature *)(uintptr_t)1;
        litryn_command_outcome o;
        CHECK(litryn_command_signature_create(litryn_allocator_system(), &f, 1, command_limits(),
                                              &o, &out) == LITRYN_OK);
        CHECK(o == LITRYN_COMMAND_INVALID_SCHEMA &&
              out == (litryn_command_signature *)(uintptr_t)1);
    }
    /* Letters, digits and hyphens, a hyphen only before a letter or digit (LANGUAGE §12). */
    CHECK(!litryn_name_valid((const unsigned char *)"_font-size", 10, false));
    CHECK(!litryn_name_valid((const unsigned char *)"font_size", 9, false));
    CHECK(!litryn_name_valid((const unsigned char *)"font-", 5, false));
    CHECK(!litryn_name_valid((const unsigned char *)"font--size", 10, false));
    CHECK(litryn_name_valid((const unsigned char *)"col-1", 5, false));
    CHECK(litryn_command_reserved((const unsigned char *)"lua", 3) &&
          litryn_command_reserved((const unsigned char *)"heading", 7) &&
          litryn_command_reserved((const unsigned char *)"include", 7) &&
          litryn_command_reserved((const unsigned char *)"cite", 4)); /* Set aside: planned. */
    CHECK(!litryn_command_reserved((const unsigned char *)"component", 9) &&
          !litryn_command_reserved((const unsigned char *)"scope", 5));
    const char *generic_names[] = {"tokens", "namespace", "chapter", "field"};
    for (size_t i = 0; i < sizeof(generic_names) / sizeof(generic_names[0]); ++i)
        CHECK(!litryn_command_reserved((const unsigned char *)generic_names[i],
                                       strlen(generic_names[i])));
    litryn_command_field f = {
        .name = bytes("value"),
        .type = LITRYN_COMMAND_STRING,
        .has_default = true,
        .default_value = {.type = LITRYN_COMMAND_STRING, .as.string = bytes("default")}};
    for (size_t mode = 0; mode < 5; ++mode)
    {
        litryn_command_field fields[2] = {f, f};
        litryn_command_signature *s = NULL;
        litryn_command_outcome o;
        if (mode == 1)
        {
            /* The subject is written first in the arguments; the body is never it. */
            fields[0] = (litryn_command_field){.name = bytes("body"),
                                               .type = LITRYN_COMMAND_CONTENT,
                                               .ordered = true,
                                               .subject = true};
        }
        if (mode == 2)
        {
            fields[0].type = LITRYN_COMMAND_CONTENT;
            fields[0].default_value.type = LITRYN_COMMAND_CONTENT;
        }
        if (mode == 3)
        {
            fields[0].type = LITRYN_COMMAND_LENGTH;
            fields[0].default_value.type = LITRYN_COMMAND_LENGTH;
        }
        if (mode == 4)
            fields[0].ordered = true;
        CHECK(litryn_command_signature_create(litryn_allocator_system(), fields, mode == 0 ? 2 : 1,
                                              command_limits(), &o, &s) == LITRYN_OK);
        CHECK(
            o == (mode == 2 ? LITRYN_COMMAND_UNSUPPORTED_DEFAULT : LITRYN_COMMAND_INVALID_SCHEMA) &&
            s == NULL);
    }
    test_allocator_state state = {.fail_on_attempt = 1};
    litryn_command_signature *s = (litryn_command_signature *)(uintptr_t)1;
    litryn_command_outcome outcome = LITRYN_COMMAND_UNKNOWN_INPUT;
    CHECK(litryn_command_signature_create(test_allocator_make(&state), &f, 1, command_limits(),
                                          &outcome, &s) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(outcome == LITRYN_COMMAND_UNKNOWN_INPUT &&
          s == (litryn_command_signature *)(uintptr_t)1 && state.live_count == 0);
    state.fail_on_attempt = 0;
    CHECK(litryn_command_signature_create(test_allocator_make(&state), &f, 1, command_limits(),
                                          &outcome, &s) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    litryn_command_field sentinel;
    memset(&sentinel, 0x51, sizeof(sentinel));
    litryn_command_field field = sentinel;
    CHECK(litryn_command_signature_field(s, 1, &field) == LITRYN_ERROR_INVALID_ARGUMENT &&
          memcmp(&field, &sentinel, sizeof(field)) == 0);
    litryn_command_signature_destroy(s);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS native signature/name/default validation, query sentinels and allocation retry");
    return true;
}

static bool string_byte_budgets(void)
{
    const struct
    {
        const char *spelling, *decoded;
        size_t decoded_length, repeats;
    } cases[] = {{"A", "A", 1, 256},
                 {"\\u{41}", "A", 1, 256},
                 {"A", "A", 1, 8},
                 {"\\u{41}", "A", 1, 8},
                 {"\\n\\t\\u{0}", "\n\t\0", 3, 16},
                 {"\\u{1f642}", "\xf0\x9f\x99\x82", 4, 16},
                 {"A\\n\\t\\u{0}\\u{1f642}B",
                  "A\n\t\0\xf0\x9f\x99\x82"
                  "B",
                  9, 1}};

    const litryn_command_field field = {.name = bytes("s"), .type = LITRYN_COMMAND_STRING};
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, command_limits(),
                                          &outcome, &signature) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
        {
            char source[4096];
            char expected[2048];
            size_t used = 0;
            size_t decoded = 0;
            memcpy(source, "\\x(s: \"", 7);
            used = 7;
            const size_t unit = strlen(cases[c].spelling);
            for (size_t i = 0; i < cases[c].repeats; ++i)
            {
                memcpy(source + used, cases[c].spelling, unit);
                used += unit;
                memcpy(expected + decoded, cases[c].decoded, cases[c].decoded_length);
                decoded += cases[c].decoded_length;
            }
            memcpy(source + used, "\")", 3);
            const size_t charge = 2 + unit * cases[c].repeats; /* command/field names + fragments */
            fixture f;
            CHECK(create(&f, source, mode));
            for (unsigned compact = 0; compact < (mode == 2 ? 2u : 1u); ++compact)
            {
                if (compact)
                    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                          LITRYN_OK);
                const size_t caps[] = {64, charge - 1, charge, charge + 1};
                for (size_t k = 0; k < 4; ++k)
                {
                    litryn_command_bind_request q = binding_request(&f, "x", signature);
                    q.limits.bytes = caps[k];
                    litryn_command_report r;
                    CHECK(litryn_command_bind(litryn_allocator_system(), &q, &r) == LITRYN_OK);
                    if (caps[k] < charge)
                    {
                        if (r.outcome != LITRYN_COMMAND_LIMIT)
                            fprintf(stderr,
                                    "String case=%zu cap=%zu outcome=%d charge=%zu decoded=%zu "
                                    "reads=%zu\n",
                                    c, caps[k], r.outcome, r.work.flow.bytes, r.work.decoded_bytes,
                                    r.work.source_bytes);
                        CHECK(r.outcome == LITRYN_COMMAND_LIMIT && r.result == NULL &&
                              r.work.flow.exceeded == LITRYN_FLOW_LIMIT_BYTES &&
                              r.work.flow.bytes <= caps[k] && r.work.decoded_bytes == 0);
                    }
                    else
                    {
                        CHECK(r.outcome == LITRYN_COMMAND_BOUND && r.work.flow.bytes == charge &&
                              r.work.flow.exceeded == LITRYN_FLOW_LIMIT_NONE &&
                              r.work.decoded_bytes == decoded);
                        const size_t literal_reads = c == 0 || c == 2 ? decoded : c == 6 ? 2u : 0u;
                        CHECK(r.work.source_bytes == 2 + literal_reads);
                        litryn_command_field got_field;
                        litryn_command_input input;
                        CHECK(litryn_command_binding_input(r.result, 0, &got_field, &input) ==
                                  LITRYN_OK &&
                              input.value.as.string.length == decoded &&
                              memcmp(input.value.as.string.data, expected, decoded) == 0);
                        litryn_command_binding_destroy(r.result);
                    }
                }
            }
            char unchanged[4096];
            CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, strlen(source),
                                     unchanged) == LITRYN_OK &&
                  memcmp(unchanged, source, strlen(source)) == 0);
            destroy(&f);
        }
    litryn_command_signature_destroy(signature);
    puts("PASS String byte budgets: literal/known/Unicode/NUL/mixed, exact boundaries, actual "
         "reads, canonical/reusable/fragmented/compacted");
    return true;
}

static bool string_failures(void)
{
    fixture f;
    CHECK(create(&f, "\\x(s: \"A\\n\\u{0}\\u{1f642}B\")", 2));
    litryn_authored_handle value;
    CHECK(find_kind(f.authored, litryn_authored_result_root(f.authored),
                    LITRYN_AUTHORED_STRING_LITERAL, &value));
    litryn_vector buffer;
    CHECK(litryn_vector_init(&buffer, litryn_allocator_system(), 1, 1) == LITRYN_OK &&
          litryn_vector_append(&buffer, "prefix", 6) == LITRYN_OK);
    size_t reads = 999;
    bool valid = true;
    litryn_flow_budget budget = {.max_visits = 1000, .max_bytes = 3};
    CHECK(litryn_authored_decode_string(f.source, source_id, f.authored, value, &budget, &buffer,
                                        &reads, &valid) == LITRYN_ERROR_LIMIT);
    CHECK(buffer.length == 6 && memcmp(buffer.data, "prefix", 6) == 0 && reads == 999 && valid &&
          budget.bytes == 3 && budget.exceeded == LITRYN_FLOW_LIMIT_BYTES);
    CHECK(litryn_authored_decode_string(f.source, source_id, f.authored, value, NULL, &buffer,
                                        &reads, &valid) == LITRYN_OK &&
          valid && reads == 2 && buffer.length == 14 &&
          memcmp((const char *)buffer.data + 6,
                 "A\n\0\xf0\x9f\x99\x82"
                 "B",
                 8) == 0);
    litryn_vector_destroy(&buffer);

    const litryn_command_field field = {.name = bytes("s"), .type = LITRYN_COMMAND_STRING};
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, command_limits(),
                                          &outcome, &signature) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    litryn_command_bind_request q = binding_request(&f, "x", signature);
    q.limits.bytes = 20; /* two names + 1 + 2 + 5 + 9 + 1 */
    litryn_command_report prior;
    CHECK(litryn_command_bind(litryn_allocator_system(), &q, &prior) == LITRYN_OK &&
          prior.outcome == LITRYN_COMMAND_BOUND);
    test_allocator_state state = {0};
    litryn_command_report report;
    CHECK(litryn_command_bind(test_allocator_make(&state), &q, &report) == LITRYN_OK &&
          report.outcome == LITRYN_COMMAND_BOUND);
    const size_t attempts = state.attempts;
    litryn_command_binding_destroy(report.result);
    CHECK(state.live_count == 0);
    for (size_t i = 1; i <= attempts; ++i)
    {
        state = (test_allocator_state){.fail_on_attempt = i};
        litryn_command_report sentinel;
        memset(&sentinel, 0x51, sizeof(sentinel));
        report = sentinel;
        CHECK(litryn_command_bind(test_allocator_make(&state), &q, &report) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              memcmp(&report, &sentinel, sizeof(report)) == 0 && state.live_count == 0 &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_command_bind(test_allocator_make(&state), &q, &report) == LITRYN_OK &&
              report.outcome == LITRYN_COMMAND_BOUND);
        for (size_t which = 0; which < 2; ++which)
        {
            litryn_command_field got;
            litryn_command_input input;
            CHECK(litryn_command_binding_input(which ? prior.result : report.result, 0, &got,
                                               &input) == LITRYN_OK &&
                  input.value.as.string.length == 8 &&
                  memcmp(input.value.as.string.data,
                         "A\n\0\xf0\x9f\x99\x82"
                         "B",
                         8) == 0);
        }
        litryn_command_binding_destroy(report.result);
        CHECK(state.live_count == 0);
    }
    litryn_command_binding_destroy(prior.result);
    litryn_command_signature_destroy(signature);
    destroy(&f);
    printf("PASS escaped String rollback, NULL-budget decoding, retained binding and %zu allocator "
           "retries\n",
           attempts);
    return true;
}

/* The copy a binding owns must keep every relocated attribute usable. */
static bool constrained_signature_copies(void)
{
    const litryn_command_bytes choices[] = {bytes("a"), bytes("b"), bytes("cc")};
    litryn_command_field fields[] = {
        {.name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true},
        {.name = bytes("pick"),
         .type = LITRYN_COMMAND_SYMBOL,
         .choices = choices,
         .choice_count = 3,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_SYMBOL, .as.string = bytes("cc")}}};
    litryn_command_signature *s = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), fields, 2, command_limits(),
                                          &outcome, &s) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    fixture f;
    CHECK(create(&f, "\\x(pick: b){A}", 0));
    litryn_command_bind_request r = binding_request(&f, "x", s);
    litryn_command_report report;
    CHECK(litryn_command_bind(litryn_allocator_system(), &r, &report) == LITRYN_OK &&
          report.outcome == LITRYN_COMMAND_BOUND);
    litryn_command_signature_destroy(s);
    /* The binding's own copy survives its source signature. */
    litryn_command_field copied;
    litryn_command_input input;
    CHECK(litryn_command_binding_input(report.result, 1, &copied, &input) == LITRYN_OK);
    CHECK(copied.choice_count == 3 && copied.choices[2].length == 2 &&
          memcmp(copied.choices[2].data, "cc", 2) == 0 && input.value.as.string.length == 1 &&
          copied.default_value.as.string.length == 2 &&
          memcmp(copied.default_value.as.string.data, "cc", 2) == 0);
    litryn_command_binding_destroy(report.result);
    destroy(&f);
    puts("PASS constrained schema copies and binding-owned attributes");
    return true;
}

/* `()` is an empty option list on any command; a body after one that takes none, `{}` included,
 * is a body too many (LANGUAGE §12 "Tokens"). */
static bool empty_bodies(void)
{
    const litryn_command_field field = {
        .name = bytes("s"),
        .type = LITRYN_COMMAND_STRING,
        .has_default = true,
        .default_value = {.type = LITRYN_COMMAND_STRING, .as.string = bytes("x")}};
    litryn_command_signature *s = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, command_limits(),
                                          &outcome, &s) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);

    const struct
    {
        const char *source;
        litryn_command_outcome outcome;
    } cases[] = {{"\\plain()", LITRYN_COMMAND_BOUND},
                 {"\\plain(s: \"y\")", LITRYN_COMMAND_BOUND},
                 {"\\plain{}", LITRYN_COMMAND_INPUT_COUNT},
                 {"\\plain(s: \"y\"){}", LITRYN_COMMAND_INPUT_COUNT},
                 {"\\plain{ }", LITRYN_COMMAND_INPUT_COUNT},
                 {"\\plain{x}", LITRYN_COMMAND_INPUT_COUNT}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_command_bind_request r = binding_request(&f, "plain", s);
        litryn_command_report report;
        CHECK(litryn_command_bind(litryn_allocator_system(), &r, &report) == LITRYN_OK);
        if (report.outcome != cases[i].outcome)
            fprintf(stderr, "empty case %zu outcome %d\n", i, report.outcome);
        CHECK(report.outcome == cases[i].outcome);
        litryn_command_binding_destroy(report.result);
        destroy(&f);
    }
    litryn_command_signature_destroy(s);
    puts("PASS empty options bind as none, and a body after a command that takes none refuses");
    return true;
}

/* The subject is the one input a call may write first without its name. */
static bool subjects(void)
{
    const litryn_command_field fields[] = {
        {.name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true},
        {.name = bytes("depth"), .type = LITRYN_COMMAND_STRING, .subject = true},
        {.name = bytes("marked"),
         .type = LITRYN_COMMAND_BOOLEAN,
         .has_default = true,
         .default_value = {.type = LITRYN_COMMAND_BOOLEAN}}};
    litryn_command_signature *s = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), fields, 3, command_limits(),
                                          &outcome, &s) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);

    const struct
    {
        const char *source;
        litryn_command_outcome outcome;
    } cases[] = {
        {"\\measured(\"2.4 m\"){wall}", LITRYN_COMMAND_BOUND},
        {"\\measured(\"2.4 m\", marked: true){wall}", LITRYN_COMMAND_BOUND},
        {"\\measured(depth: \"2.4 m\"){wall}", LITRYN_COMMAND_BOUND},
        {"\\measured(marked: true, \"2.4 m\"){wall}", LITRYN_COMMAND_POSITIONAL_INPUT},
        {"\\measured(\"2.4 m\", depth: \"3 m\"){wall}", LITRYN_COMMAND_DUPLICATE_INPUT},
        {"\\measured(2pt){wall}", LITRYN_COMMAND_TYPE_ERROR},
        {"\\measured{wall}", LITRYN_COMMAND_MISSING_INPUT},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        litryn_command_bind_request r = binding_request(&f, "measured", s);
        litryn_command_report report;
        CHECK(litryn_command_bind(litryn_allocator_system(), &r, &report) == LITRYN_OK);
        if (report.outcome != cases[i].outcome)
            fprintf(stderr, "subject case %zu outcome %d expected %d\n", i, report.outcome,
                    cases[i].outcome);
        CHECK(report.outcome == cases[i].outcome);
        if (report.result)
        {
            litryn_command_field field;
            litryn_command_input input;
            CHECK(litryn_command_binding_input(report.result, 1, &field, &input) == LITRYN_OK &&
                  field.subject && input.presence == LITRYN_COMMAND_SUPPLIED &&
                  input.value.as.string.length == 5 &&
                  memcmp(input.value.as.string.data, "2.4 m", 5) == 0);
        }
        litryn_command_binding_destroy(report.result);
        destroy(&f);
    }
    litryn_command_signature_destroy(s);
    puts("PASS subject binding: first and unnamed only, typed, duplicated by name");
    return true;
}

int main(void)
{
    if (!constrained_signature_copies() || !string_failures() || !string_byte_budgets() ||
        !binding_cases() || !exact_values() || !failures() || !signatures() || !subjects() ||
        !empty_bodies())
        return 1;
    puts("PASS command signatures and authored binding");
    return 0;
}
