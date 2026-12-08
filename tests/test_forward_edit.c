#include "authored_edit.h"
#include "command_fixture.h"

static bool bind_body(fixture *f, const char *text, unsigned mode, litryn_command_report *bound,
                      litryn_content_binding *body, litryn_authored_handle *leaf)
{
    CHECK(create(f, text, mode));
    litryn_command_field field = {
        .name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true};
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome;
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, command_limits(),
                                          &outcome, &signature) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    litryn_command_bind_request request = binding_request(f, "identity", signature);
    request.version = 0;
    CHECK(litryn_command_bind(litryn_allocator_system(), &request, bound) == LITRYN_OK &&
          bound->outcome == LITRYN_COMMAND_BOUND);
    litryn_command_input input;
    CHECK(litryn_command_binding_input(bound->result, 0, &field, &input) == LITRYN_OK &&
          input.presence == LITRYN_COMMAND_SUPPLIED);
    *body = (litryn_content_binding){
        .source = f->source, .authored = f->authored, .reference = input.value.as.content};
    *leaf = litryn_authored_handle_null();
    (void)find_kind(f->authored, body->reference.content, LITRYN_AUTHORED_TEXT, leaf);
    litryn_command_signature_destroy(signature);
    return true;
}

static bool construction(void)
{
    fixture f;
    litryn_command_report bound;
    litryn_content_binding body;
    litryn_authored_handle leaf;
    CHECK(bind_body(&f, "\\identity{Body}", 0, &bound, &body, &leaf));
    litryn_command_association association;
    CHECK(litryn_command_binding_association(bound.result, &association) == LITRYN_OK);
    const litryn_content_definition definition = {
        .name = (const unsigned char *)"identity", .name_length = 8, .ordinal = 0};
    const litryn_content_command command = {.identity = association.identity,
                                            .invocation = association.invocation,
                                            .definitions = &definition,
                                            .definition_count = 1};
    litryn_content_builder *b = NULL;
    CHECK(litryn_content_builder_create(
              litryn_allocator_system(), (litryn_content_limits){1000000, 1000, 1000, 10000, 100},
              (litryn_content_generator){.source_id = source_id,
                                         .revision = association.revision,
                                         .source_length = association.source_length},
              &b) == LITRYN_OK);
    CHECK(litryn_content_builder_command(b, &command) == LITRYN_OK);
    litryn_content_outcome o;
    litryn_content_handle direct;
    litryn_content_handle forward;
    litryn_content_handle wrapped;
    litryn_content_handle plain;
    litryn_content_handle generated;
    litryn_content_handle twice;
    CHECK(litryn_command_content_input(b, bound.result, 0, f.source, f.authored, &o, &direct) ==
              LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_forward(b, direct, &o, &forward) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_authored(b, &body, &o, &plain) == LITRYN_OK);
    CHECK(litryn_content_text(b, (const unsigned char *)"Body", 4, &o, &generated) == LITRYN_OK);
    CHECK(litryn_content_sequence(b, &direct, 1, &o, &wrapped) == LITRYN_OK);
    const litryn_content_handle refused[] = {plain, generated, wrapped, forward};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        twice = direct;
        CHECK(litryn_content_forward(b, refused[i], &o, &twice) == LITRYN_OK &&
              o == LITRYN_CONTENT_INVALID_INPUT && twice.index == direct.index);
    }
    CHECK(litryn_content_presentation(b, LITRYN_CONTENT_STRONG, direct, NULL, 0, &o, &wrapped) ==
          LITRYN_OK);
    CHECK(litryn_content_forward(b, wrapped, &o, &twice) == LITRYN_OK &&
          o == LITRYN_CONTENT_INVALID_INPUT);
    CHECK(litryn_command_content_input(b, bound.result, 1, f.source, f.authored, &o, &twice) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_content_value *value = NULL;
    CHECK(litryn_content_finish(b, forward, &o, &value) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(b);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    litryn_content_node node;
    CHECK(litryn_content_inspect(value, litryn_content_root(value), &node) == LITRYN_OK &&
          node.kind == LITRYN_CONTENT_FORWARD && node.child_count == 1 &&
          node.reference.identity == association.identity);
    litryn_content_destroy(value);
    return true;
}

static bool scoped(const char *original, const char *replacement, const char *expected,
                   unsigned mode)
{
    fixture f;
    litryn_command_report bound;
    litryn_content_binding body;
    litryn_authored_handle leaf;
    CHECK(bind_body(&f, original, mode, &bound, &body, &leaf));
    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    litryn_authored_text_edit_request r = {.source = f.source,
                                           .syntax = f.syntax,
                                           .result = f.authored,
                                           .source_id = source_id,
                                           .expected_revision = litryn_source_revision(f.source),
                                           .expected_length = strlen(original),
                                           .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                           .target = leaf,
                                           .replacement = replacement,
                                           .replacement_length = strlen(replacement)};
    const litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection selection = {0};
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement measured;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection,
                                             &capability, &measured) == LITRYN_OK &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    const size_t needed = measured.authored_records_inspected > measured.syntax_records_inspected
                              ? measured.authored_records_inspected
                              : measured.syntax_records_inspected;
    CHECK(needed > 1);
    for (size_t cap = needed - 1; cap <= needed + 1; ++cap)
    {
        litryn_authored_content_scope limited = scope;
        limited.records = cap;
        litryn_authored_edit_selection probe = {.start = 999, .length = 777};
        litryn_authored_edit_capability result = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        const litryn_result status = litryn_authored_content_text_query(
            litryn_allocator_system(), &r, limited, &probe, &result, NULL);
        if (cap < needed)
        {
            CHECK(status == LITRYN_ERROR_LIMIT && probe.start == 999 && probe.length == 777 &&
                  result == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET);
        }
        else
        {
            CHECK(status == LITRYN_OK && result == LITRYN_AUTHORED_EDIT_CAPABLE &&
                  probe.start == selection.start && probe.length == selection.length);
        }
    }
    r.selection = selection;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &r, &plan, &disposition,
                                                &capability, NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL);
    test_allocator_state state = {0};
    CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&state), &r, scope, &plan,
                                                   &disposition, &capability, NULL) == LITRYN_OK);
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        fprintf(stderr, "scoped capability %d: %s\n", capability, original);
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    const size_t attempts = state.attempts;
    for (size_t i = 1; i <= attempts; ++i)
    {
        test_allocator_state failing = {.fail_on_attempt = i};
        litryn_authored_text_edit_plan *candidate = plan;
        CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&failing), &r, scope,
                                                       &candidate, &disposition, &capability,
                                                       NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == plan && failing.live_count == 0 && !failing.metadata_error);
        failing.fail_on_attempt = 0;
        CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&failing), &r, scope,
                                                       &candidate, &disposition, &capability,
                                                       NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        litryn_authored_text_edit_plan_destroy(candidate);
        CHECK(failing.live_count == 0 && !failing.metadata_error);
    }
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    if (litryn_source_length(f.source) != strlen(expected))
    {
        char diagnostic[1024] = {0};
        CHECK(litryn_source_length(f.source) < sizeof(diagnostic));
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0,
                                 litryn_source_length(f.source), diagnostic) == LITRYN_OK);
        fprintf(stderr, "actual source: %s\n", diagnostic);
    }
    CHECK(litryn_source_length(f.source) == strlen(expected));
    unsigned char actual[1024];
    CHECK(strlen(expected) < sizeof(actual));
    CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, strlen(expected),
                             actual) == LITRYN_OK &&
          memcmp(actual, expected, strlen(expected)) == 0);
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection,
                                             &capability, NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(state.live_count == 0 && !state.metadata_error);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

static bool refusals(void)
{
    fixture f;
    litryn_command_report bound;
    litryn_content_binding body;
    litryn_authored_handle leaf;
    litryn_authored_handle outside;
    CHECK(bind_body(&f, "Outside.\n\n\\identity{Body}", 0, &bound, &body, &leaf));
    CHECK(find_kind(f.authored, litryn_authored_result_root(f.authored), LITRYN_AUTHORED_TEXT,
                    &outside));
    litryn_authored_text_edit_request r = {.source = f.source,
                                           .syntax = f.syntax,
                                           .result = f.authored,
                                           .source_id = source_id,
                                           .expected_revision = 1,
                                           .expected_length = litryn_source_length(f.source),
                                           .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                           .target = outside};
    litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection selection = {.start = 999};
    litryn_authored_edit_capability cap;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection, &cap,
                                             NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY && selection.start == 999);
    r.target = leaf;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &r.selection,
                                             &cap, NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_CAPABLE);
    const char *invalid[] = {"", "\1", "\r", "\xc0\xaf", "\xed\xa0\x80"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        r.replacement = invalid[i];
        r.replacement_length = strlen(invalid[i]);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        CHECK(litryn_authored_content_text_plan_create(litryn_allocator_system(), &r, scope, &plan,
                                                       &disposition, &cap, NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL &&
              litryn_source_revision(f.source) == 1);
    }
    r.replacement = "Body";
    r.replacement_length = 4;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    CHECK(litryn_authored_content_text_plan_create(litryn_allocator_system(), &r, scope, &plan,
                                                   &disposition, &cap, NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_NOOP && litryn_source_revision(f.source) == 1);
    litryn_authored_text_edit_plan_destroy(plan);
    scope.records = 1;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection, &cap,
                                             NULL) == LITRYN_ERROR_LIMIT);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    CHECK(bind_body(&f, "\\identity{Bad\xff}", 0, &bound, &body, &leaf));
    r = (litryn_authored_text_edit_request){.source = f.source,
                                            .syntax = f.syntax,
                                            .result = f.authored,
                                            .source_id = source_id,
                                            .expected_revision = 1,
                                            .expected_length = litryn_source_length(f.source),
                                            .target = leaf,
                                            .target_kind = LITRYN_AUTHORED_EDIT_TEXT};
    scope = (litryn_authored_content_scope){
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_result malformed_status = litryn_authored_content_text_query(
        litryn_allocator_system(), &r, scope, &selection, &cap, NULL);
    CHECK(malformed_status == LITRYN_OK && cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    CHECK(bind_body(&f, "\\identity{A\n-- [hidden]\nB}", 0, &bound, &body, &leaf));
    r = (litryn_authored_text_edit_request){.source = f.source,
                                            .syntax = f.syntax,
                                            .result = f.authored,
                                            .source_id = source_id,
                                            .expected_revision = 1,
                                            .expected_length = litryn_source_length(f.source),
                                            .target = leaf,
                                            .target_kind = LITRYN_AUTHORED_EDIT_TEXT};
    scope = (litryn_authored_content_scope){
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection, &cap,
                                             NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    /* Its bytes lie inside the supplied body, but a nested invocation owns it. */
    CHECK(bind_body(&f, "\\identity{\\nested{Inside}}", 0, &bound, &body, &leaf));
    r = (litryn_authored_text_edit_request){.source = f.source,
                                            .syntax = f.syntax,
                                            .result = f.authored,
                                            .source_id = source_id,
                                            .expected_revision = 1,
                                            .expected_length = litryn_source_length(f.source),
                                            .target = leaf,
                                            .target_kind = LITRYN_AUTHORED_EDIT_TEXT};
    scope = (litryn_authored_content_scope){
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection, &cap,
                                             NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
    r.expected_revision = 2;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &selection, &cap,
                                             NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

static bool partial(const char *original, size_t start, size_t length, const char *replacement,
                    const char *expected)
{
    fixture f = {0};
    litryn_command_report bound = {0};
    litryn_content_binding body;
    litryn_authored_handle leaf;
    CHECK(bind_body(&f, original, 0, &bound, &body, &leaf));
    litryn_authored_text_edit_request r = {.source = f.source,
                                           .syntax = f.syntax,
                                           .result = f.authored,
                                           .source_id = source_id,
                                           .expected_revision = 1,
                                           .expected_length = strlen(original),
                                           .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                           .target = leaf,
                                           .replacement = replacement,
                                           .replacement_length = strlen(replacement)};
    litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection envelope;
    litryn_authored_edit_capability cap;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &envelope, &cap,
                                             NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_CAPABLE);
    r.selection = (litryn_authored_edit_selection){
        envelope.start + start, length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        length ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    if (!length && start == envelope.length)
        r.selection.start_affinity = r.selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    test_allocator_state a = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&a), &r, scope, &plan,
                                                   &disposition, &cap, NULL) == LITRYN_OK);
    if (!expected)
    {
        if (plan || cap != LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY || a.live_count)
            fprintf(stderr,
                    "multiline boundary plan=%d disposition=%d capability=%d live=%zu start=%zu "
                    "length=%zu\n",
                    plan != NULL, (int)disposition, (int)cap, a.live_count, envelope.start,
                    envelope.length);
        CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY && !a.live_count);
        CHECK(litryn_source_revision(f.source) == 1 &&
              litryn_source_length(f.source) == strlen(original));
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
        return true;
    }
    CHECK(cap == LITRYN_AUTHORED_EDIT_CAPABLE && plan);
    size_t allocations = a.attempts;
    for (size_t i = 1; i <= allocations; ++i)
    {
        test_allocator_state fail = {.fail_on_attempt = i};
        litryn_authored_text_edit_plan *candidate = plan;
        CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&fail), &r, scope,
                                                       &candidate, &disposition, &cap,
                                                       NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
              candidate == plan && !fail.live_count);
        fail.fail_on_attempt = 0;
        CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&fail), &r, scope,
                                                       &candidate, &disposition, &cap,
                                                       NULL) == LITRYN_OK &&
              candidate);
        litryn_authored_text_edit_plan_destroy(candidate);
        CHECK(!fail.live_count && !fail.metadata_error);
    }
    for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edit) == LITRYN_OK);
        CHECK(edit.start >= envelope.start &&
              edit.start + edit.delete_length <= envelope.start + envelope.length);
    }
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK);
    unsigned char bytes[512];
    CHECK(strlen(expected) < sizeof(bytes));
    CHECK(litryn_source_length(f.source) == strlen(expected));
    CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, strlen(expected),
                             bytes) == LITRYN_OK &&
          !memcmp(bytes, expected, strlen(expected)));
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(!a.live_count && !a.metadata_error);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

/* What text shows for a body over a, -, line ends and `\-`: an independent decoding. `\-` is a
 * soft hyphen (shown "~" here), a hyphen when a hyphen follows; a line end reads as a space. Each
 * source byte's contribution starts at its own offset, so `at[i]` is the shown length before
 * byte i. */
static size_t shown(const char *body, size_t length, char *out, size_t *at)
{
    size_t n = 0;
    for (size_t i = 0; i < length;)
    {
        at[i] = n;
        if (body[i] == '\\' && i + 1 < length && body[i + 1] == '-')
        {
            at[i + 1] = n;
            out[n++] = i + 2 < length && body[i + 2] == '-' ? '-' : '~';
            i += 2;
            continue;
        }
        out[n++] = body[i] == '\n' ? ' ' : body[i];
        ++i;
    }
    at[length] = n;
    return n;
}

/* The engine's text of the body's one Text node, written as `shown` writes it. */
static bool engine_text(fixture *f, const litryn_content_binding *body, char *out, size_t *length)
{
    litryn_authored_handle leaf = litryn_authored_handle_null();
    CHECK(find_kind(f->authored, body->reference.content, LITRYN_AUTHORED_TEXT, &leaf));
    size_t count;
    CHECK(litryn_authored_result_text_fragment_count(f->authored, leaf, &count) == LITRYN_OK);
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_text_fragment fragment;
        CHECK(litryn_authored_result_text_fragment(f->authored, leaf, i, &fragment) == LITRYN_OK);
        if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            CHECK(n + fragment.origin.length < 256);
            CHECK(litryn_source_copy(f->source, litryn_source_revision(f->source),
                                     fragment.origin.start, fragment.origin.length,
                                     out + n) == LITRYN_OK);
            n += fragment.origin.length;
        }
        else
        {
            CHECK(n + 1 < 256);
            out[n++] = fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ? ' '
                       : fragment.value == 0x00ad                            ? '~'
                                                                             : (char)fragment.value;
        }
    }
    *length = n;
    return true;
}

/* Edits over bodies of a, -, line ends, `\--` and `\-` never open a comment and never change
 * what any hyphen means: the text after every planned edit is the text before with the edit
 * made, as decoded independently. Planners may refuse; most edits must succeed. */
static bool hyphen_edits_keep_text(void)
{
    litryn_u32 state = UINT32_C(0x5eed2d);
    size_t planned = 0;
    size_t refused = 0;
    for (size_t iteration = 0; iteration < 400; ++iteration)
    {
#define NEXT() (state ^= state << 13u, state ^= state >> 17u, state ^= state << 5u, state)
        char body[64];
        size_t length = 0;
        const size_t lines = 1 + NEXT() % 3;
        for (size_t line = 0; line < lines; ++line)
        {
            if (line)
                body[length++] = '\n';
            const size_t start = length;
            const size_t width = 1 + NEXT() % 4;
            for (size_t k = 0; k < width; ++k)
            {
                const unsigned pick = NEXT() % 5;
                if (pick == 4 && length > start && body[length - 1] != '-')
                {
                    memcpy(body + length, "\\-", 2); /* A soft hyphen, never before a hyphen. */
                    length += 2;
                    continue;
                }
                body[length++] = pick < 2 ? 'a' : '-';
                if (body[length - 1] == '-' && length >= 3 && body[length - 3] == '\\' &&
                    body[length - 2] == '-')
                    body[length - 1] = 'a'; /* `\-` stays a soft hyphen. */
            }
            if (length - start >= 2 && body[start] == '-' && body[start + 1] == '-')
            {
                memmove(body + start + 1, body + start, length - start);
                body[start] = '\\';
                ++length;
            }
        }
        char original[96];
        CHECK(snprintf(original, sizeof(original), "\\identity{%.*s}", (int)length, body) > 0);
        char before[128];
        size_t before_at[65];
        const size_t before_length = shown(body, length, before, before_at);
        /* A selection never splits an escape. */
        size_t from;
        size_t to;
        do
        {
            from = NEXT() % (length + 1);
            to = from + (NEXT() % 3 == 0 ? NEXT() % (length - from + 1) : 0);
        } while ((from < length && from && body[from - 1] == '\\') ||
                 (to < length && to && body[to - 1] == '\\'));
        char payload[4];
        const size_t payload_length = to > from && NEXT() % 3 == 0 ? 0 : 1 + NEXT() % 3;
        for (size_t k = 0; k < payload_length; ++k)
            payload[k] = NEXT() % 2 ? '-' : 'a';
#undef NEXT
        fixture f = {0};
        litryn_command_report bound = {0};
        litryn_content_binding content;
        litryn_authored_handle leaf;
        CHECK(bind_body(&f, original, 0, &bound, &content, &leaf));
        litryn_authored_text_edit_request r = {.source = f.source,
                                               .syntax = f.syntax,
                                               .result = f.authored,
                                               .source_id = source_id,
                                               .expected_revision = 1,
                                               .expected_length = strlen(original),
                                               .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                               .target = leaf,
                                               .replacement = payload,
                                               .replacement_length = payload_length};
        const litryn_authored_content_scope scope = {
            .content = content.reference.content, .records = 10000, .bytes = 1000000};
        litryn_authored_edit_selection envelope;
        litryn_authored_edit_capability cap;
        CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &envelope,
                                                 &cap, NULL) == LITRYN_OK);
        r.selection = (litryn_authored_edit_selection){
            envelope.start + from, to - from, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            to > from ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
        if (from == to && from == length)
            r.selection.start_affinity = r.selection.end_affinity =
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        CHECK(litryn_authored_content_text_plan_create(litryn_allocator_system(), &r, scope, &plan,
                                                       &disposition, &cap, NULL) == LITRYN_OK);
        if (!plan || disposition != LITRYN_AUTHORED_EDIT_PREPARED)
        {
            ++refused;
            litryn_authored_text_edit_plan_destroy(plan);
            litryn_command_binding_destroy(bound.result);
            destroy(&f);
            continue;
        }
        ++planned;
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK);
        litryn_authored_text_edit_plan_destroy(plan);
        char after[128];
        const size_t after_length = litryn_source_length(f.source);
        CHECK(after_length < sizeof(after));
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, after_length,
                                 after) == LITRYN_OK);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
        after[after_length] = '\0';
        /* The expected text: before, with the selection's shown text replaced by the payload. */
        char expected[128];
        size_t n = 0;
        memcpy(expected, before, before_at[from]);
        n = before_at[from];
        for (size_t k = 0; k < payload_length; ++k)
            expected[n++] = payload[k];
        memcpy(expected + n, before + before_at[to], before_length - before_at[to]);
        n += before_length - before_at[to];
        char actual[256];
        size_t actual_length = 0;
        CHECK(bind_body(&f, after, 0, &bound, &content, &leaf));
        CHECK(engine_text(&f, &content, actual, &actual_length));
        if (actual_length != n || memcmp(actual, expected, n))
            fprintf(stderr,
                    "hyphen edit [%s] %zu..%zu <- \"%.*s\": [%s] shows \"%.*s\", not \"%.*s\"\n",
                    original, from, to, (int)payload_length, payload, after, (int)actual_length,
                    actual, (int)n, expected);
        CHECK(actual_length == n && !memcmp(actual, expected, n));
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    CHECK(planned > refused);
    printf("PASS hyphen edits keep their text: planned=%zu refused=%zu\n", planned, refused);
    return true;
}

static bool text_at(const litryn_authored_result *result, litryn_authored_handle node,
                    size_t position, litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, node, &info) == LITRYN_OK);
    if (info.kind == LITRYN_AUTHORED_TEXT)
    {
        for (size_t i = 0; i < info.origin_count; ++i)
        {
            litryn_authored_origin o;
            CHECK(litryn_authored_result_origin(result, node, i, &o) == LITRYN_OK);
            if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE && position >= o.start &&
                position - o.start <= o.length)
            {
                *out = node;
                return true;
            }
        }
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        CHECK(litryn_authored_result_child(result, node, i, &child) == LITRYN_OK);
        if (text_at(result, child, position, out))
            return true;
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        CHECK(litryn_authored_result_entry(result, node, i, &entry) == LITRYN_OK);
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
            text_at(result, entry.target, position, out))
            return true;
    }
    return false;
}

static bool root_parity(const char *original, const litryn_authored_text_edit_request *scoped,
                        litryn_authored_content_action action,
                        const litryn_authored_text_edit_plan *plan)
{
    const size_t prefix = 10;
    const size_t length = strlen(original);
    if (strncmp(original, "\\identity{", prefix) || original[length - 1] != '}')
        return true;
    char body[1024];
    memcpy(body, original + prefix, length - prefix - 1);
    body[length - prefix - 1] = 0;
    fixture f;
    CHECK(create(&f, body, 0));
    litryn_authored_handle root;
    litryn_authored_handle text;
    litryn_authored_handle paragraph = litryn_authored_handle_null();
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    const size_t position = scoped->selection.start - prefix;
    CHECK(text_at(f.authored, root, position, &text));
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f.authored, root, &info) == LITRYN_OK);
    size_t selected = SIZE_MAX;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info node;
        CHECK(litryn_authored_result_child(f.authored, root, i, &child) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f.authored, child, &node) == LITRYN_OK);
        for (size_t j = 0; j < node.origin_count; ++j)
        {
            litryn_authored_origin o;
            CHECK(litryn_authored_result_origin(f.authored, child, j, &o) == LITRYN_OK);
            if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE && position >= o.start &&
                position - o.start <= o.length)
            {
                paragraph = child;
                selected = i;
                break;
            }
        }
        if (selected != SIZE_MAX)
            break;
    }
    CHECK(selected != SIZE_MAX);
    litryn_authored_text_edit_plan *root_plan = NULL;
    litryn_authored_edit_disposition d;
    litryn_authored_edit_capability cap;
    litryn_authored_edit_selection caret = scoped->selection;
    caret.start = position;
    if (action == LITRYN_AUTHORED_CONTENT_BREAK && caret.length)
    {
        const litryn_authored_format_range_request r = {
            .first = {.source = f.source,
                      .syntax = f.syntax,
                      .result = f.authored,
                      .source_id = source_id,
                      .expected_revision = litryn_source_revision(f.source),
                      .expected_length = strlen(body),
                      .paragraph = paragraph,
                      .text = text,
                      .selection = caret},
            .last_paragraph = paragraph,
            .last_text = text,
            .roles = {LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT}};
        litryn_authored_format_range *range = NULL;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_format_range_create(litryn_allocator_system(), &r, &range, &cap,
                                                  &work) == LITRYN_OK &&
              range);
        CHECK(litryn_authored_range_paragraph_break_plan(litryn_allocator_system(), range,
                                                         scoped->line_ending, &root_plan, &d, &cap,
                                                         &work) == LITRYN_OK);
        litryn_authored_format_range_destroy(range);
    }
    else if (action == LITRYN_AUTHORED_CONTENT_BREAK)
    {
        const litryn_authored_paragraph_break_request r = {.source = f.source,
                                                           .syntax = f.syntax,
                                                           .result = f.authored,
                                                           .source_id = source_id,
                                                           .expected_revision =
                                                               litryn_source_revision(f.source),
                                                           .expected_length = strlen(body),
                                                           .paragraph = paragraph,
                                                           .text = text,
                                                           .caret = caret,
                                                           .line_ending = scoped->line_ending};
        CHECK(litryn_authored_paragraph_break_plan_create(litryn_allocator_system(), &r, &root_plan,
                                                          &d, &cap, NULL) == LITRYN_OK);
    }
    else
    {
        litryn_authored_handle neighbor;
        const bool backward = action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD;
        CHECK(litryn_authored_result_child(f.authored, root, backward ? selected - 1 : selected + 1,
                                           &neighbor) == LITRYN_OK);
        const litryn_authored_paragraph_join_request r = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = source_id,
            .expected_revision = litryn_source_revision(f.source),
            .expected_length = strlen(body),
            .left = backward ? neighbor : paragraph,
            .right = backward ? paragraph : neighbor,
            .separator = LITRYN_AUTHORED_EDIT_JOIN_NONE};
        litryn_authored_formatted_text sides[2] = {0};
        CHECK(litryn_authored_paragraph_join_stage(litryn_allocator_system(), &r, sides, &root_plan,
                                                   &d, &cap, NULL) == LITRYN_OK);
        for (size_t i = 0; i < 2; ++i)
            litryn_authored_profile_projection_destroy(sides[i].projection);
    }
    CHECK(root_plan && cap == LITRYN_AUTHORED_EDIT_CAPABLE);
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    CHECK(count == litryn_authored_text_edit_plan_edit_count(root_plan));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_source_edit a;
        litryn_source_edit b;
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &a) == LITRYN_OK &&
              litryn_authored_text_edit_plan_edit(root_plan, i, &b) == LITRYN_OK);
        CHECK(a.start == b.start + prefix && a.delete_length == b.delete_length &&
              a.insert_length == b.insert_length &&
              (!a.insert_length || !memcmp(a.insert, b.insert, a.insert_length)));
    }
    litryn_authored_edit_post_selection a;
    litryn_authored_edit_post_selection b;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &a) == LITRYN_OK &&
          litryn_authored_text_edit_plan_post_selection(root_plan, &b) == LITRYN_OK);
    CHECK(a.start == b.start + prefix && a.length == 0 && b.length == 0 &&
          a.start_affinity == b.start_affinity && a.kind == b.kind);
    litryn_authored_text_edit_plan_destroy(root_plan);
    destroy(&f);
    return true;
}

static bool structure(const char *marked, const char *expected,
                      litryn_authored_content_action action,
                      litryn_authored_edit_line_ending ending, unsigned mode)
{
    char original[1024];
    const char *mark = strchr(marked, '|');
    CHECK(mark);
    const size_t position = (size_t)(mark - marked);
    CHECK(strlen(marked) < sizeof(original));
    memcpy(original, marked, position);
    strcpy(original + position, mark + 1);
    char *finish = strchr(original, '|');
    const size_t selected_length = finish ? (size_t)(finish - original) - position : 0;
    if (finish)
        memmove(finish, finish + 1, strlen(finish));
    char wanted[1024];
    size_t expected_post = SIZE_MAX;
    if (expected && strchr(expected, '^'))
    {
        strcpy(wanted, expected);
        char *post = strchr(wanted, '^');
        expected_post = (size_t)(post - wanted);
        memmove(post, post + 1, strlen(post));
        expected = wanted;
    }
    fixture f;
    litryn_command_report bound;
    litryn_content_binding body;
    litryn_authored_handle leaf;
    CHECK(bind_body(&f, original, mode == 3 ? 2 : mode, &bound, &body, &leaf));
    if (mode == 3)
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    const bool marker = !strncmp(mark + 1, "\\blankline", 10);
    if (marker)
    {
        litryn_authored_node_info content;
        CHECK(litryn_authored_result_node(f.authored, body.reference.content, &content) ==
              LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < content.child_count; ++i)
        {
            litryn_authored_handle child;
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_child(f.authored, body.reference.content, i, &child) ==
                  LITRYN_OK);
            CHECK(litryn_authored_result_node(f.authored, child, &info) == LITRYN_OK);
            if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                continue;
            for (size_t j = 0; j < info.origin_count; ++j)
            {
                litryn_authored_origin origin;
                CHECK(litryn_authored_result_origin(f.authored, child, j, &origin) == LITRYN_OK);
                if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.start == position)
                {
                    leaf = child;
                    found = true;
                }
            }
        }
        CHECK(found);
    }
    else
        CHECK(text_at(f.authored, body.reference.content, position, &leaf));
    litryn_authored_text_edit_request r = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = source_id,
        .expected_revision = litryn_source_revision(f.source),
        .expected_length = strlen(original),
        .target_kind = marker ? LITRYN_AUTHORED_EDIT_BLANKLINE : LITRYN_AUTHORED_EDIT_TEXT,
        .target = leaf,
        .selection = {position, selected_length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      selected_length ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                      : LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        .line_ending = ending};
    const litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 100000, .bytes = 1000000};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition d;
    litryn_authored_edit_capability cap;
    litryn_authored_edit_measurement work;
    if (action == LITRYN_AUTHORED_CONTENT_REPLACE)
    {
        r.replacement = "Hello * world";
        r.replacement_length = 13;
    }
    litryn_authored_edit_selection envelope = {0};
    if (!marker)
        CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &r, scope, &envelope,
                                                 &cap, NULL) == LITRYN_OK);
    if (!marker && cap == LITRYN_AUTHORED_EDIT_CAPABLE &&
        position == envelope.start + envelope.length)
        r.selection.start_affinity = r.selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_text_edit_plan *sentinel = (litryn_authored_text_edit_plan *)&r;
    litryn_authored_content_scope wrong = scope;
    wrong.content = leaf;
    CHECK(litryn_authored_content_structure_plan_create(litryn_allocator_system(), &r, wrong,
                                                        action, &sentinel, &d, &cap,
                                                        NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_authored_text_edit_plan *)&r);
    litryn_authored_text_edit_request outside = r;
    outside.selection.start = 0;
    CHECK(litryn_authored_content_structure_plan_create(litryn_allocator_system(), &outside, scope,
                                                        action, &plan, &d, &cap,
                                                        NULL) == LITRYN_OK &&
          !plan && d == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
    if (selected_length)
    {
        for (unsigned rejected = 0; rejected < 6; ++rejected)
        {
            litryn_authored_text_edit_request bad = r;
            litryn_authored_content_action bad_action = action;
            if (rejected == 0)
                bad_action = LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD;
            if (rejected == 1)
                bad_action = LITRYN_AUTHORED_CONTENT_DELETE_FORWARD;
            if (rejected == 2)
            {
                bad.replacement = "x";
                bad.replacement_length = 1;
            }
            if (rejected == 3)
                bad.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
            if (rejected == 4)
                bad.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
            if (rejected == 5)
                bad.selection.end_affinity = (litryn_authored_edit_affinity)99;
            litryn_authored_text_edit_plan *candidate = sentinel;
            CHECK(litryn_authored_content_structure_plan_create(
                      litryn_allocator_system(), &bad, scope, bad_action, &candidate, &d, &cap,
                      NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  candidate == sentinel);
        }
    }
    test_allocator_state a = {0};
    CHECK(litryn_authored_content_structure_plan_create(test_allocator_make(&a), &r, scope, action,
                                                        &plan, &d, &cap, &work) == LITRYN_OK);
    if (expected)
    {
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE)
            fprintf(stderr, "structural refusal %d: %s\n", cap, marked);
        CHECK(plan && d == LITRYN_AUTHORED_EDIT_PREPARED && cap == LITRYN_AUTHORED_EDIT_CAPABLE);
        /* Root edge Enter uses transient gaps; native scopes deliberately persist markers.
         * Marker correction has its own directional oracle below. */
        if (!(action == LITRYN_AUTHORED_CONTENT_BREAK &&
              (position == envelope.start ||
               position + selected_length == envelope.start + envelope.length)) &&
            !strstr(original, "\\blankline{}"))
            CHECK(root_parity(original, &r, action, plan));
        for (size_t i = 1; i <= a.attempts; ++i)
        {
            test_allocator_state fail = {.fail_on_attempt = i};
            litryn_authored_text_edit_plan *candidate = plan;
            CHECK(litryn_authored_content_structure_plan_create(
                      test_allocator_make(&fail), &r, scope, action, &candidate, &d, &cap, NULL) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  candidate == plan);
            CHECK(!fail.live_count && !fail.metadata_error);
            fail.fail_on_attempt = 0;
            CHECK(litryn_authored_content_structure_plan_create(test_allocator_make(&fail), &r,
                                                                scope, action, &candidate, &d, &cap,
                                                                NULL) == LITRYN_OK &&
                  candidate && d == LITRYN_AUTHORED_EDIT_PREPARED);
            litryn_authored_text_edit_plan_destroy(candidate);
            CHECK(!fail.live_count && !fail.metadata_error);
        }
        if (selected_length)
        {
            litryn_authored_origin interior = {0};
            litryn_authored_node_info content;
            CHECK(litryn_authored_result_node(f.authored, scope.content, &content) == LITRYN_OK);
            for (size_t i = 0; i < content.origin_count; ++i)
            {
                litryn_authored_origin o;
                CHECK(litryn_authored_result_origin(f.authored, scope.content, i, &o) == LITRYN_OK);
                if (o.role == LITRYN_AUTHORED_ORIGIN_BODY)
                    interior = o;
            }
            size_t start;
            size_t length;
            CHECK(litryn_authored_text_edit_plan_footprint(plan, &start, &length) == LITRYN_OK);
            CHECK(start >= interior.start && start <= interior.start + interior.length &&
                  length <= interior.start + interior.length - start);
            for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
            {
                litryn_source_edit edit;
                CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edit) == LITRYN_OK);
                CHECK(edit.start >= interior.start &&
                      edit.start <= interior.start + interior.length &&
                      edit.delete_length <= interior.start + interior.length - edit.start);
            }
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
            CHECK(expected_post == SIZE_MAX || post.start == expected_post);
            CHECK(post.length == 0 && post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
            CHECK(expected_post == SIZE_MAX ||
                  post.kind == (!strncmp(expected + expected_post, "\\blankline{}", 12)
                                    ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                    : LITRYN_AUTHORED_EDIT_POST_TEXT));
            printf("scoped selected break: allocations=%zu bytes=%zu authored=%zu syntax=%zu "
                   "contexts=%zu events=%zu fragments=%zu context_bytes=%zu edits=%zu "
                   "insert_bytes=%zu\n",
                   a.attempts, work.allocated_bytes, work.authored_records_inspected,
                   work.syntax_records_inspected, work.profile_contexts_inspected,
                   work.profile_events_inspected, work.text_fragments_inspected,
                   work.context_bytes_inspected, litryn_authored_text_edit_plan_edit_count(plan),
                   work.emitted_insert_bytes);
        }
        bool changed = false;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed);
        char actual[1024] = {0};
        CHECK(litryn_source_length(f.source) < sizeof(actual));
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0,
                                 litryn_source_length(f.source), actual) == LITRYN_OK);
        if (strcmp(actual, expected))
            fprintf(stderr, "structural actual: %s\nexpected: %s\n", actual, expected);
        CHECK(!strcmp(actual, expected));
        litryn_authored_text_edit_plan *candidate = plan;
        CHECK(litryn_authored_content_structure_plan_create(litryn_allocator_system(), &r, scope,
                                                            action, &candidate, &d, &cap, NULL) ==
                  LITRYN_ERROR_REVISION_MISMATCH &&
              candidate == plan);
    }
    else
        CHECK(!plan && d == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(!a.live_count && !a.metadata_error);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

static bool content_at(const litryn_authored_result *result, litryn_authored_handle node,
                       size_t position, litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, node, &info) == LITRYN_OK);
    bool found = false;
    if (info.kind == LITRYN_AUTHORED_CONTENT)
    {
        for (size_t i = 0; i < info.origin_count; ++i)
        {
            litryn_authored_origin o;
            CHECK(litryn_authored_result_origin(result, node, i, &o) == LITRYN_OK);
            if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE && position >= o.start &&
                position - o.start < o.length)
            {
                *out = node;
                found = true;
            }
        }
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle c;
        CHECK(litryn_authored_result_child(result, node, i, &c) == LITRYN_OK);
        if (content_at(result, c, position, out))
            return true;
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry e;
        CHECK(litryn_authored_result_entry(result, node, i, &e) == LITRYN_OK);
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
            content_at(result, e.target, position, out))
            return true;
    }
    return found;
}

static bool scope_authority(void)
{
    const char original[] = "\\identity{AB}\n\n\\readonly{CD}";
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        litryn_command_report bound;
        litryn_content_binding body;
        litryn_authored_handle leaf;
        litryn_authored_handle other;
        CHECK(bind_body(&f, original, mode, &bound, &body, &leaf));
        CHECK(content_at(f.authored, litryn_authored_result_root(f.authored), strlen(original) - 2,
                         &other));
        CHECK(!litryn_authored_handle_equal(other, body.reference.content));
        litryn_authored_text_edit_request r = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = source_id,
            .expected_revision = litryn_source_revision(f.source),
            .expected_length = strlen(original),
            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
            .target = leaf,
            .selection = {11, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
        litryn_authored_content_scope scope = {
            .content = body.reference.content, .records = 100000, .bytes = 1000000};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_text_edit_plan *candidate = NULL;
        litryn_authored_edit_disposition d;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_content_structure_plan_create(litryn_allocator_system(), &r, scope,
                                                            LITRYN_AUTHORED_CONTENT_BREAK, &plan,
                                                            &d, &cap, &work) == LITRYN_OK &&
              plan);
        scope.content = other;
        CHECK(litryn_authored_content_structure_plan_create(
                  litryn_allocator_system(), &r, scope, LITRYN_AUTHORED_CONTENT_BREAK, &candidate,
                  &d, &cap, NULL) == LITRYN_OK &&
              !candidate && d == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        scope.content = body.reference.content;
        for (size_t limit = 0; limit < 2; ++limit)
        {
            litryn_authored_content_scope limited = scope;
            if (limit)
                limited.bytes = strlen(original) - 1;
            else
                limited.records = 1;
            candidate = plan;
            CHECK(litryn_authored_content_structure_plan_create(
                      litryn_allocator_system(), &r, limited, LITRYN_AUTHORED_CONTENT_BREAK,
                      &candidate, &d, &cap, NULL) == LITRYN_ERROR_LIMIT &&
                  candidate == plan);
        }
        for (size_t delimiter = 9; delimiter <= 12; delimiter += 3)
        {
            r.selection.start = delimiter;
            candidate = NULL;
            CHECK(litryn_authored_content_structure_plan_create(
                      litryn_allocator_system(), &r, scope, LITRYN_AUTHORED_CONTENT_BREAK,
                      &candidate, &d, &cap, NULL) == LITRYN_OK &&
                  !candidate && d == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        }
        size_t start;
        size_t length;
        CHECK(litryn_authored_text_edit_plan_footprint(plan, &start, &length) == LITRYN_OK &&
              start >= 10 && start + length <= 12);
        printf("scoped split storage=%u records=%zu syntax=%zu context=%zu allocations=%zu "
               "bytes=%zu edits=%zu insert=%zu\n",
               mode, work.authored_records_inspected, work.syntax_records_inspected,
               work.context_bytes_inspected, work.allocation_calls, work.allocated_bytes,
               work.emitted_edit_count, work.emitted_insert_bytes);
        litryn_authored_text_edit_plan_destroy(plan);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    return true;
}

static bool structures(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        CHECK(structure("\\identity{First para|graph.}", "\\identity{First para\n\ngraph.}",
                        LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, mode));
        CHECK(structure("\\identity{First para|graph.}", "\\identity{First para\r\n\r\ngraph.}",
                        LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_CRLF, mode));
        CHECK(structure("\\identity{First para|graph.}", "\\identity{First para\r\rgraph.}",
                        LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_CR, mode));
        CHECK(structure("\\identity{First para|\n\ngraph.}", "\\identity{First paragraph.}",
                        LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, LITRYN_AUTHORED_EDIT_LINE_LF,
                        mode));
        CHECK(structure("\\identity{First para\n\n|graph.}", "\\identity{First paragraph.}",
                        LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD, LITRYN_AUTHORED_EDIT_LINE_LF,
                        mode));
    }
    for (unsigned mode = 0; mode < 3; ++mode)
        for (unsigned ending = 0; ending < 3; ++ending)
        {
            const char *separator = ending == 0 ? "\n\n" : ending == 1 ? "\r\n\r\n" : "\r\r";
            char expected[256];
            snprintf(expected, sizeof(expected),
                     "\xef\xbb\xbf\\identity{A%s\\blankline{}}\r\n-- outside", separator);
            CHECK(structure("\xef\xbb\xbf\\identity{A|}\r\n-- outside", expected,
                            LITRYN_AUTHORED_CONTENT_BREAK, (litryn_authored_edit_line_ending)ending,
                            mode));
            snprintf(expected, sizeof(expected),
                     "\xef\xbb\xbf\\identity{\\blankline{}%s\\blankline{}}\r\n-- outside",
                     separator);
            CHECK(structure("\xef\xbb\xbf\\identity{|\\blankline{}}\r\n-- outside", expected,
                            LITRYN_AUTHORED_CONTENT_BREAK, (litryn_authored_edit_line_ending)ending,
                            mode));
            CHECK(structure("\xef\xbb\xbf\\identity{|\\blankline{}}\r\n-- outside",
                            "\xef\xbb\xbf\\identity{Hello * world}\r\n-- outside",
                            LITRYN_AUTHORED_CONTENT_REPLACE,
                            (litryn_authored_edit_line_ending)ending, mode));
            for (unsigned direction = LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD;
                 direction <= LITRYN_AUTHORED_CONTENT_DELETE_FORWARD; ++direction)
                CHECK(structure("\xef\xbb\xbf\\identity{|\\blankline{}}\r\n-- outside",
                                "\xef\xbb\xbf\\identity{}\r\n-- outside",
                                (litryn_authored_content_action)direction,
                                (litryn_authored_edit_line_ending)ending, mode));
            snprintf(expected, sizeof(expected), "\\identity{\\blankline{}%s\\blankline{}}",
                     separator);
            CHECK(structure("\\identity{|\\blankline{}}", expected, LITRYN_AUTHORED_CONTENT_BREAK,
                            (litryn_authored_edit_line_ending)ending, mode));
            CHECK(structure("\\identity{|\\blankline{}}", "\\identity{Hello * world}",
                            LITRYN_AUTHORED_CONTENT_REPLACE,
                            (litryn_authored_edit_line_ending)ending, mode));
            CHECK(structure("\\identity{|\\blankline{}}", "\\identity{}",
                            LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD,
                            (litryn_authored_edit_line_ending)ending, mode));
            CHECK(structure("\\identity{|\\blankline{}}", "\\identity{}",
                            LITRYN_AUTHORED_CONTENT_DELETE_FORWARD,
                            (litryn_authored_edit_line_ending)ending, mode));
            snprintf(expected, sizeof(expected), "\\identity{A%sB}", separator);
            CHECK(structure("\\identity{A\n\n|\\blankline{}\n\nB}", expected,
                            LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD,
                            (litryn_authored_edit_line_ending)ending, mode));
            CHECK(structure("\\identity{A\n\n|\\blankline{}\n\nB}", expected,
                            LITRYN_AUTHORED_CONTENT_DELETE_FORWARD,
                            (litryn_authored_edit_line_ending)ending, mode));
        }
    CHECK(structure("\xef\xbb\xbf\\identity{|\\blankline{}}\r\n-- outside",
                    "\xef\xbb\xbf\\identity{Hello * world}\r\n-- outside",
                    LITRYN_AUTHORED_CONTENT_REPLACE, LITRYN_AUTHORED_EDIT_LINE_CRLF, 2));
    CHECK(structure("\\identity{|\\blankline(\n-- [ owned ]\n )}", NULL,
                    LITRYN_AUTHORED_CONTENT_BREAK, 0, 0));
    CHECK(structure("\\identity{|\\blankline(x:1)}", NULL, LITRYN_AUTHORED_CONTENT_BREAK, 0, 0));
    CHECK(structure("\\identity{|First.}", "\\identity{\\blankline{}\n\nFirst.}",
                    LITRYN_AUTHORED_CONTENT_BREAK, 0, 0));
    CHECK(structure("\\identity{First.|}", "\\identity{First.\n\n\\blankline{}}",
                    LITRYN_AUTHORED_CONTENT_BREAK, 0, 0));
    CHECK(structure("Before.\n\n\\identity{|First.}\n\nAfter.", NULL,
                    LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD, 0, 0));
    CHECK(structure("Before.\n\n\\identity{First.|}\n\nAfter.", NULL,
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{First.|\n\n\\nested{Second.}\n\nThird.}", NULL,
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{Before \\strong{mid|dle} after.}",
                    "\\identity{Before \\strong{mid\n\ndle} after.}", LITRYN_AUTHORED_CONTENT_BREAK,
                    0, 0));

    CHECK(structure("\\identity{\\strong{A|  }\n\n\\emph{  B}}", "\\identity{\\strong{A}\\emph{B}}",
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{1|\n\n. item}", "\\identity{1. item}",
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{First.|\n-- comment\n\nSecond.}", NULL,
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{First.|\n\n\\blankline{}\n\nSecond.}",
                    "\\identity{First.\n\nSecond.}", LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{First.|\n\n\\newline{}}", NULL,
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, 0, 0));
    CHECK(structure("\\identity{\\format(font-size: 15pt){mid|dle}}", NULL,
                    LITRYN_AUTHORED_CONTENT_BREAK, 0, 0));
    CHECK(structure("\xef\xbb\xbf\\identity{First para|graph.\r\n\r\nSecond.}\r\n",
                    "\xef\xbb\xbf\\identity{First para\r\n\r\ngraph.\r\n\r\nSecond.}\r\n",
                    LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_CRLF, 2));
    CHECK(structure("\xef\xbb\xbf\\identity{First paragraph.|\r\n\r\nSecond.}\r\n",
                    "\xef\xbb\xbf\\identity{First paragraph.Second.}\r\n",
                    LITRYN_AUTHORED_CONTENT_DELETE_FORWARD, LITRYN_AUTHORED_EDIT_LINE_CRLF, 2));
    return true;
}

static bool vacant_scope(void)
{
    size_t swept = 0;
    const char *trivia[] = {"", " ", "\t", "\n\n", "\r\n\r\n", "\r\r"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (unsigned ending = 0; ending < 3; ++ending)
            for (size_t ti = 0; ti < sizeof(trivia) / sizeof(trivia[0]); ++ti)
                for (unsigned action = 0; action < 4; ++action)
                {
                    char original[256];
                    char expected[256];
                    char actual[256] = {0};
                    snprintf(original, sizeof(original), "\xef\xbb\xbf\\identity{%s}\r\n-- outside",
                             trivia[ti]);
                    fixture f;
                    litryn_command_report bound;
                    litryn_content_binding body;
                    litryn_authored_handle leaf;
                    CHECK(bind_body(&f, original, mode, &bound, &body, &leaf));
                    litryn_authored_text_edit_request r = {
                        .source = f.source,
                        .syntax = f.syntax,
                        .result = f.authored,
                        .source_id = source_id,
                        .expected_revision = litryn_source_revision(f.source),
                        .expected_length = strlen(original),
                        .target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START,
                        .target = body.reference.content,
                        .line_ending = (litryn_authored_edit_line_ending)ending};
                    litryn_authored_content_scope scope = {
                        .content = body.reference.content, .records = 100000, .bytes = 1000000};
                    litryn_authored_paragraph_gap gap = {0};
                    litryn_authored_edit_measurement gap_work;
                    litryn_authored_edit_capability cap;
                    const litryn_result gap_status =
                        litryn_authored_content_gap_query(&r, scope, 0, &gap, &cap, &gap_work);
                    if (ti == 1 || ti == 2)
                    {
                        litryn_authored_node_info info;
                        CHECK(litryn_authored_result_node(f.authored, body.reference.content,
                                                          &info) == LITRYN_OK &&
                              info.child_count == 1);
                        CHECK(gap_status == LITRYN_OK && gap.slot_count == 2 &&
                              cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY);
                        litryn_authored_text_edit_plan *denied = NULL;
                        litryn_authored_edit_disposition disposition;
                        CHECK(litryn_authored_content_structure_plan_create(
                                  litryn_allocator_system(), &r, scope,
                                  (litryn_authored_content_action)action, &denied, &disposition,
                                  &cap, NULL) == LITRYN_OK &&
                              !denied && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
                        litryn_command_binding_destroy(bound.result);
                        destroy(&f);
                        continue;
                    }
                    CHECK(gap_status == LITRYN_OK && cap == LITRYN_AUTHORED_EDIT_CAPABLE &&
                          gap.slot == 0 && gap.slot_count == 1);
                    CHECK(gap.position == (size_t)(strchr(original, '}') - original));
                    r.selection = (litryn_authored_edit_selection){
                        gap.position, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                    if (action == LITRYN_AUTHORED_CONTENT_REPLACE)
                    {
                        r.replacement = "Hello * world";
                        r.replacement_length = 13;
                    }
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    test_allocator_state memory = {0};
                    CHECK(litryn_authored_content_structure_plan_create(
                              test_allocator_make(&memory), &r, scope,
                              (litryn_authored_content_action)action, &plan, &disposition, &cap,
                              NULL) == LITRYN_OK);
                    if (action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD ||
                        action == LITRYN_AUTHORED_CONTENT_DELETE_FORWARD)
                        CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                              cap == LITRYN_AUTHORED_EDIT_CAPABLE);
                    else
                    {
                        CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                        const size_t sites = memory.attempts;
                        swept += sites;
                        for (size_t site = 1; site <= sites; ++site)
                        {
                            test_allocator_state fail = {.fail_on_attempt = site};
                            litryn_authored_text_edit_plan *candidate = plan;
                            CHECK(litryn_authored_content_structure_plan_create(
                                      test_allocator_make(&fail), &r, scope,
                                      (litryn_authored_content_action)action, &candidate,
                                      &disposition, &cap, NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
                                  candidate == plan && !fail.live_count);
                            fail.fail_on_attempt = 0;
                            CHECK(litryn_authored_content_structure_plan_create(
                                      test_allocator_make(&fail), &r, scope,
                                      (litryn_authored_content_action)action, &candidate,
                                      &disposition, &cap, NULL) == LITRYN_OK);
                            litryn_authored_text_edit_plan_destroy(candidate);
                            CHECK(!fail.live_count && !fail.metadata_error);
                        }
                        litryn_authored_edit_post_selection post;
                        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) ==
                              LITRYN_OK);
                        CHECK(post.kind == (action == LITRYN_AUTHORED_CONTENT_BREAK
                                                ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                                : LITRYN_AUTHORED_EDIT_POST_TEXT));
                        bool changed = false;
                        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
                                  LITRYN_OK &&
                              changed);
                    }
                    const char *insert = action == LITRYN_AUTHORED_CONTENT_REPLACE ? "Hello * world"
                                         : action == LITRYN_AUTHORED_CONTENT_BREAK ? "\\blankline{}"
                                                                                   : "";
                    snprintf(expected, sizeof(expected),
                             "\xef\xbb\xbf\\identity{%s%s}\r\n-- outside", trivia[ti], insert);
                    CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0,
                                             litryn_source_length(f.source), actual) == LITRYN_OK);
                    if (strcmp(actual, expected))
                        fprintf(stderr, "vacant source: %s expected %s\n", actual, expected);
                    CHECK(!strcmp(actual, expected));
                    litryn_authored_text_edit_plan_destroy(plan);
                    CHECK(!memory.live_count && !memory.metadata_error);
                    litryn_command_binding_destroy(bound.result);
                    destroy(&f);
                }
    fprintf(stdout, "vacant scoped planner: %zu precommit allocation failures/retries\n", swept);
    return true;
}

static bool selected_breaks(void)
{
    CHECK(structure("\\identity{ab |cd| ef}", "\\identity{ab\\space{}\n\n^\\space{}ef}",
                    LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    CHECK(structure("\\identity{a\xc3|\xa9|b}", NULL, LITRYN_AUTHORED_CONTENT_BREAK,
                    LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    CHECK(structure("\\identity{a|b\\strong{}c|d}", NULL, LITRYN_AUTHORED_CONTENT_BREAK,
                    LITRYN_AUTHORED_EDIT_LINE_LF, 0));

    const char *separators[] = {"\n\n", "\r\n\r\n", "\r\r"};
    const char *selected[] = {"ab|cd|ef", "|ab|cdef", "abcd|ef|", "|abcdef|"};
    const char *left[] = {"ab", "\\blankline{}", "abcd", "\\blankline{}"};
    const char *right[] = {"ef", "cdef", "\\blankline{}", "\\blankline{}"};
    for (unsigned mode = 0; mode < 4; ++mode)
        for (size_t policy = 0; policy < 3; ++policy)
            for (size_t shape = 0; shape < 4; ++shape)
            {
                char original[512];
                char expected[512];
                snprintf(original, sizeof(original), "\\identity{%s}", selected[shape]);
                snprintf(expected, sizeof(expected), "\\identity{%s%s^%s}", left[shape],
                         separators[policy], right[shape]);
                CHECK(structure(original, expected, LITRYN_AUTHORED_CONTENT_BREAK,
                                (litryn_authored_edit_line_ending)policy, mode));
            }
    const char *formats[] = {"strong", "emph"};
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i)
    {
        char original[512];
        char expected[512];
        snprintf(original, sizeof(original), "\\identity{\\%s{ab|cd|ef}}", formats[i]);
        snprintf(expected, sizeof(expected), "\\identity{\\%s{ab}\n\n\\%s{^ef}}", formats[i],
                 formats[i]);
        CHECK(structure(original, expected, LITRYN_AUTHORED_CONTENT_BREAK,
                        LITRYN_AUTHORED_EDIT_LINE_LF, 0));
        snprintf(original, sizeof(original), "\\identity{\\%s{|ab|cdef}}", formats[i]);
        snprintf(expected, sizeof(expected), "\\identity{\\blankline{}\n\n\\%s{^cdef}}",
                 formats[i]);
        CHECK(structure(original, expected, LITRYN_AUTHORED_CONTENT_BREAK,
                        LITRYN_AUTHORED_EDIT_LINE_LF, 0));
        snprintf(original, sizeof(original), "\\identity{\\%s{abcd|ef|}}", formats[i]);
        snprintf(expected, sizeof(expected), "\\identity{\\%s{abcd}\n\n^\\blankline{}}",
                 formats[i]);
        CHECK(structure(original, expected, LITRYN_AUTHORED_CONTENT_BREAK,
                        LITRYN_AUTHORED_EDIT_LINE_LF, 0));
        snprintf(original, sizeof(original), "\\identity{\\%s{|abcdef|}}", formats[i]);
        CHECK(structure(original, "\\identity{\\blankline{}\n\n^\\blankline{}}",
                        LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    }
    CHECK(structure("\\identity{a|é😀|b}", "\\identity{a\n\n^b}", LITRYN_AUTHORED_CONTENT_BREAK,
                    LITRYN_AUTHORED_EDIT_LINE_LF, 2));
    CHECK(structure("\\identity{a|\\*|b}", "\\identity{a\n\n^b}", LITRYN_AUTHORED_CONTENT_BREAK,
                    LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    CHECK(structure("\xef\xbb\xbf-- outside\r\n\\identity{ab|cd|ef}\r\n-- keep",
                    "\xef\xbb\xbf-- outside\r\n\\identity{ab\r\n\r\n^ef}\r\n-- keep",
                    LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_CRLF, 2));
    CHECK(structure("\\identity{a|b\\strong{c}d|e}", NULL, LITRYN_AUTHORED_CONTENT_BREAK,
                    LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    CHECK(structure("\\identity{a|b\\newline{}c|d}", NULL, LITRYN_AUTHORED_CONTENT_BREAK,
                    LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    CHECK(structure("\\identity{\\format(font-size:12pt){ab|cd|ef}}", NULL,
                    LITRYN_AUTHORED_CONTENT_BREAK, LITRYN_AUTHORED_EDIT_LINE_LF, 0));
    return true;
}

#ifdef LITRYN_TEST_FORWARD_RANGE
#include "test_forward_range_source.h"
#endif

/* Native logical stops can name complete atoms, never bytes inside a command or
 * a UTF-8 scalar. Unsupported attempts leave source and plan ownership unchanged. */
static bool scoped_hard_break_boundaries(void)
{
    const char *source = "\\identity{é\\newline{}😀}";
    fixture f;
    litryn_command_report bound;
    litryn_content_binding body;
    litryn_authored_handle leaf;
    CHECK(bind_body(&f, source, 0, &bound, &body, &leaf));
    litryn_authored_text_edit_request request = {.source = f.source,
                                                 .syntax = f.syntax,
                                                 .result = f.authored,
                                                 .source_id = source_id,
                                                 .expected_revision = 1,
                                                 .expected_length = strlen(source),
                                                 .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                                 .target = leaf,
                                                 .replacement = "X",
                                                 .replacement_length = 1};
    const litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection envelope;
    litryn_authored_edit_capability capability;
    CHECK(litryn_authored_content_text_query(litryn_allocator_system(), &request, scope, &envelope,
                                             &capability, NULL) == LITRYN_OK &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    for (size_t offset = 1; offset < 16; ++offset)
    {
        if (offset == 2 || offset == 12)
            continue;
        request.selection = (litryn_authored_edit_selection){envelope.start + offset, 0,
                                                             LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                             LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
        test_allocator_state memory = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&memory), &request,
                                                       scope, &plan, &disposition, &capability,
                                                       NULL) == LITRYN_OK &&
              !plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION);
        CHECK(!memory.live_count && !memory.metadata_error &&
              litryn_source_revision(f.source) == 1);
    }
    char actual[128] = {0};
    CHECK(litryn_source_copy(f.source, 1, 0, strlen(source), actual) == LITRYN_OK &&
          !strcmp(actual, source));
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

/* A named wrapper uses the same acquired source range and literal boundaries;
 * the semantic caller separately proves the named declaration is current. */
static bool named_style_range(void)
{
    const char *const sources[] = {"\\identity{Alpha βeta.}",
                                   "\xef\xbb\xbf-- keep\r\n\\identity{\\strong{Alpha βeta.}}\r\n",
                                   "\\identity{Alpha βeta. --[[keep]]}"};
    for (size_t row = 0; row < sizeof(sources) / sizeof(*sources); ++row)
    {
        const char *source = sources[row];
        char longest[64];
        memset(longest, 'x', 63);
        longest[63] = 0;
        const char *name = row == 1 ? longest : "accent";
        fixture f = {0};
        litryn_command_report bound;
        litryn_content_binding body;
        litryn_authored_handle leaf;
        CHECK(bind_body(&f, source, 0, &bound, &body, &leaf));
        const size_t start = (size_t)(strstr(source, "βeta") - source);
        litryn_authored_text_edit_request request = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = source_id,
            .expected_revision = 1,
            .expected_length = strlen(source),
            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
            .target = leaf,
            .selection = {.start = start,
                          .length = 5,
                          .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_format_range *range = NULL;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_content_format_range_create(
                  litryn_allocator_system(), &request, leaf,
                  (litryn_authored_content_scope){
                      .content = body.reference.content, .records = 10000, .bytes = 1000000},
                  &range, &capability, &work) == LITRYN_OK &&
              range);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        test_allocator_state memory = {0};
        CHECK(litryn_authored_named_style_range_plan(
                  test_allocator_make(&memory), range, (const unsigned char *)name, strlen(name),
                  &plan, &disposition, &capability, &work) == LITRYN_OK &&
              plan);
        CHECK(capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
              litryn_authored_text_edit_plan_edit_count(plan) == 2);
        const size_t attempts = memory.attempts;
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            test_allocator_state refused = {.fail_on_attempt = fail};
            litryn_authored_text_edit_plan *unchanged = plan;
            CHECK(litryn_authored_named_style_range_plan(test_allocator_make(&refused), range,
                                                         (const unsigned char *)name, strlen(name),
                                                         &unchanged, &disposition, &capability,
                                                         &work) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(unchanged == plan && !refused.live_count && !refused.metadata_error);
        }
        const char *bad[] = {
            "",          "none",
            "true",      "false",
            "bad--name", "bad){\\lua{evil}}",
            "a.b.c",     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"};
        for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        {
            litryn_authored_text_edit_plan *unchanged = plan;
            CHECK(litryn_authored_named_style_range_plan(
                      litryn_allocator_system(), range, (const unsigned char *)bad[i],
                      strlen(bad[i]), &unchanged, &disposition, &capability,
                      &work) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  unchanged == plan);
        }
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed);
        char actual[256], expected[256];
        size_t length = litryn_source_length(f.source);
        CHECK(length < sizeof(actual) &&
              litryn_source_copy(f.source, 2, 0, length, actual) == LITRYN_OK);
        actual[length] = 0;
        CHECK(snprintf(expected, sizeof(expected), "%.*s\\format(%s){βeta}%s", (int)start, source,
                       name, source + start + 5) > 0 &&
              !strcmp(actual, expected));
        litryn_authored_text_edit_plan *unchanged = plan;
        CHECK(litryn_authored_named_style_range_plan(
                  litryn_allocator_system(), range, (const unsigned char *)name, strlen(name),
                  &unchanged, &disposition, &capability, &work) == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(unchanged == plan);
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(!memory.live_count && !memory.metadata_error);
        litryn_authored_format_range_destroy(range);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    return true;
}

static bool paragraph_style_range(void)
{
    const struct
    {
        const char *body, *expected;
    } cases[] = {
        {"|Alpha βeta.|", "\\block(caption){Alpha βeta.}"},
        {"|Alpha βeta.|\n\nNext.", "\\block(caption){Alpha βeta.\n}\nNext."},
        /* A comment line before the paragraph stays outside its block; one inside it refuses. */
        {"\n-- [lead]\n \\strong{|Alpha} \\emph{βeta.|}",
         "\n-- [lead]\n\\block(caption){ \\strong{Alpha} \\emph{βeta.}}"},
        {"\n-- [lead]\n \\strong{|Alpha}\n-- [middle]\n \\emph{βeta.|}", NULL},
        {"\\strong{|Alpha} \\emph{βeta.|}", "\\block(caption){\\strong{Alpha} \\emph{βeta.}}"},
        /* The closer would precede a trailing line comment on its own line. */
        {"|Alpha βeta.|\n-- keep\r\n", NULL},
        {"Al|pha βe|ta.", NULL},
        {"|Alpha\n\nβeta.|", NULL},
        {"|Alpha\\unknown{}βeta.|", NULL},
        /* A block holds blocks: the paragraph's own block goes around one it holds. */
        {"|Alpha\\block(caption){βeta.|}", "\\block(caption){Alpha\\block(caption){βeta.}}"}};

    for (size_t row = 0; row < sizeof(cases) / sizeof(*cases); ++row)
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            const bool root = row + 1 == sizeof(cases) / sizeof(*cases);
            const char *prefix = root ? "" : "\xef\xbb\xbf-- untouched\r\n\\identity{";
            const char *suffix = root ? "" : "}\r\n-- after";
            char body[256], source[512], expected[512], actual[512];
            size_t positions[2] = {0}, n = 0, k = 0;
            for (size_t i = 0; cases[row].body[i]; ++i)
                if (cases[row].body[i] == '|')
                {
                    CHECK(k < 2);
                    positions[k++] = n;
                }
                else
                    body[n++] = cases[row].body[i];
            CHECK(k == 2);
            body[n] = 0;
            snprintf(source, sizeof(source), "%s%s%s", prefix, body, suffix);
            fixture f = {0};
            litryn_command_report bound = {0};
            litryn_content_binding binding = {0};
            litryn_authored_handle first, last;
            if (root)
            {
                CHECK(create(&f, source, mode));
                CHECK(litryn_authored_result_root_content(f.authored, &binding.reference.content) ==
                      LITRYN_OK);
            }
            else
                CHECK(bind_body(&f, source, mode, &bound, &binding, &first));
            const size_t offset = strlen(prefix);
            CHECK(text_at(f.authored, binding.reference.content, offset + positions[0], &first));
            CHECK(text_at(f.authored, binding.reference.content, offset + positions[1], &last));
            const litryn_authored_text_edit_request request = {
                .source = f.source,
                .syntax = f.syntax,
                .result = f.authored,
                .source_id = source_id,
                .expected_revision = litryn_source_revision(f.source),
                .expected_length = strlen(source),
                .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                .target = first,
                .selection = {offset + positions[0], positions[1] - positions[0],
                              LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
            litryn_authored_format_range *range = NULL;
            litryn_authored_edit_capability cap;
            litryn_authored_edit_measurement work;
            CHECK(litryn_authored_content_format_range_create(
                      litryn_allocator_system(), &request, last,
                      (litryn_authored_content_scope){
                          .content = binding.reference.content, .records = 10000, .bytes = 1000000},
                      &range, &cap, &work) == LITRYN_OK);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            test_allocator_state memory = {0};
            if (cap == LITRYN_AUTHORED_EDIT_CAPABLE)
                CHECK(litryn_authored_paragraph_style_range_plan(
                          test_allocator_make(&memory), range, (const unsigned char *)"caption", 7,
                          &plan, &disposition, &cap, &work) == LITRYN_OK);
            if (!cases[row].expected)
                CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
            else
            {
                if (!plan)
                    fprintf(stderr, "paragraph style refused row=%zu cap=%u\n", row, cap);
                CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 2);
                for (size_t fail = 1; fail <= memory.attempts; ++fail)
                {
                    test_allocator_state refused = {.fail_on_attempt = fail};
                    litryn_authored_text_edit_plan *unchanged = plan;
                    CHECK(litryn_authored_paragraph_style_range_plan(
                              test_allocator_make(&refused), range,
                              (const unsigned char *)"caption", 7, &unchanged, &disposition, &cap,
                              &work) == LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(unchanged == plan && !refused.live_count && !refused.metadata_error);
                }
                bool changed;
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      changed);
                const size_t length = litryn_source_length(f.source);
                CHECK(length < sizeof(actual) &&
                      litryn_source_copy(f.source, litryn_source_revision(f.source), 0, length,
                                         actual) == LITRYN_OK);
                actual[length] = 0;
                snprintf(expected, sizeof(expected), "%s%s%s", prefix, cases[row].expected, suffix);
                if (strcmp(actual, expected))
                    fprintf(stderr, "paragraph style row=%zu actual=[%s] expected=[%s]\n", row,
                            actual, expected);
                CHECK(!strcmp(actual, expected));
                litryn_authored_text_edit_plan *unchanged = plan;
                CHECK(litryn_authored_paragraph_style_range_plan(
                          litryn_allocator_system(), range, (const unsigned char *)"caption", 7,
                          &unchanged, &disposition, &cap,
                          &work) == LITRYN_ERROR_REVISION_MISMATCH &&
                      unchanged == plan);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(!memory.live_count && !memory.metadata_error);
            litryn_authored_format_range_destroy(range);
            litryn_command_binding_destroy(bound.result);
            destroy(&f);
        }
    return true;
}

static bool paragraph_style_reference(void)
{
    const struct
    {
        const char *body;
        bool admitted;
    } cases[] = {{"\\block(caption){|Alpha βeta.|}", true},
                 {"\\block(\n-- [header]\n caption, italic:true){\\strong{|Alpha} βeta.|}", true},
                 {"\\block(caption){|Alpha\n\nβeta.|}", false},
                 {"\\block(caption){|Alpha βeta.|\n\n -- [empty sibling]\n}", false},
                 {"\\format(caption){|Alpha βeta.|}", false},
                 {"\\block(\"caption\"){|Alpha βeta.|}", false},
                 {"\\block(caption){|Alpha\\empty βeta.|}", false},
                 {"\\block(caption){Al|pha βe|ta.}", false}};

    for (size_t row = 0; row < sizeof(cases) / sizeof(*cases); ++row)
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            const char *prefix = "\xef\xbb\xbf-- keep\r\n\\identity{";
            char body[256], source[512], expected[512], actual[512];
            size_t positions[2], n = 0, k = 0;
            for (size_t i = 0; cases[row].body[i]; ++i)
                if (cases[row].body[i] == '|')
                {
                    CHECK(k < 2);
                    positions[k++] = n;
                }
                else
                    body[n++] = cases[row].body[i];
            CHECK(k == 2);
            body[n] = 0;
            snprintf(source, sizeof(source), "%s%s}\r\n", prefix, body);
            fixture f = {0};
            litryn_command_report bound;
            litryn_content_binding binding;
            litryn_authored_handle first, last, style;
            CHECK(bind_body(&f, source, mode, &bound, &binding, &first));
            CHECK(find_kind(f.authored, binding.reference.content,
                            LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &style));
            CHECK(text_at(f.authored, binding.reference.content, strlen(prefix) + positions[0],
                          &first));
            CHECK(text_at(f.authored, binding.reference.content, strlen(prefix) + positions[1],
                          &last));
            const litryn_authored_text_edit_request request = {
                .source = f.source,
                .syntax = f.syntax,
                .result = f.authored,
                .source_id = source_id,
                .expected_revision = litryn_source_revision(f.source),
                .expected_length = strlen(source),
                .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                .target = first,
                .selection = {strlen(prefix) + positions[0], positions[1] - positions[0],
                              LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
            const litryn_authored_content_scope scope = {
                .content = binding.reference.content, .records = 10000, .bytes = 1000000};
            test_allocator_state memory = {0};
            litryn_authored_format_range *range = NULL;
            litryn_authored_edit_capability cap;
            litryn_authored_edit_measurement work;
            CHECK(litryn_authored_paragraph_style_range_create(test_allocator_make(&memory),
                                                               &request, last, scope, style, &range,
                                                               &cap, &work) == LITRYN_OK);
            if (cases[row].admitted && !range)
                fprintf(stderr, "paragraph reference acquisition row=%zu cap=%u\n", row, cap);
            const size_t acquisitions = memory.attempts;
            for (size_t fail = 1; fail <= acquisitions; ++fail)
            {
                test_allocator_state failed = {.fail_on_attempt = fail};
                litryn_authored_format_range *unchanged = (void *)(uintptr_t)1;
                CHECK(litryn_authored_paragraph_style_range_create(
                          test_allocator_make(&failed), &request, last, scope, style, &unchanged,
                          &cap, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(unchanged == (void *)(uintptr_t)1 && !failed.live_count &&
                      !failed.metadata_error);
            }
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            if (range)
                CHECK(litryn_authored_paragraph_style_range_plan(
                          test_allocator_make(&memory), range, (const unsigned char *)"body", 4,
                          &plan, &disposition, &cap, &work) == LITRYN_OK);
            if (!cases[row].admitted)
                CHECK(!plan && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
            else
            {
                CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                      litryn_authored_text_edit_plan_edit_count(plan) == 1);
                litryn_authored_text_edit_plan *rejected = plan;
                CHECK(litryn_authored_format_range_plan(
                          litryn_allocator_system(), range, LITRYN_AUTHORED_WRAPPER_STRONG,
                          LITRYN_AUTHORED_EDIT_WRAPPER_ON, &rejected, &disposition, &cap,
                          &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(rejected == plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(litryn_authored_named_style_range_plan(
                          litryn_allocator_system(), range, (const unsigned char *)"body", 4,
                          &rejected, &disposition, &cap, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(rejected == plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(litryn_authored_range_replace_plan(litryn_allocator_system(), range, "x", 1,
                                                         &rejected, &disposition, &cap,
                                                         &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(rejected == plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(litryn_authored_range_delete_plan(litryn_allocator_system(), range, &rejected,
                                                        &disposition, &cap,
                                                        &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(rejected == plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                CHECK(litryn_authored_range_paragraph_break_plan(
                          litryn_allocator_system(), range, LITRYN_AUTHORED_EDIT_LINE_LF, &rejected,
                          &disposition, &cap, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(rejected == plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                litryn_authored_text_edit_plan *same = NULL;
                CHECK(litryn_authored_paragraph_style_range_plan(
                          litryn_allocator_system(), range, (const unsigned char *)"caption", 7,
                          &same, &disposition, &cap, &work) == LITRYN_OK &&
                      same && disposition == LITRYN_AUTHORED_EDIT_NOOP);
                CHECK(litryn_authored_text_edit_plan_edit_count(same) == 0);
                litryn_authored_text_edit_plan_destroy(same);
                /* A Text's supplied body does not authorize an enclosing wrapper. */
                litryn_authored_node_info node;
                CHECK(litryn_authored_result_node(f.authored, style, &node) == LITRYN_OK);
                litryn_authored_handle inner = litryn_authored_handle_null();
                for (size_t j = 0; j < node.entry_count; ++j)
                {
                    litryn_authored_entry e;
                    CHECK(litryn_authored_result_entry(f.authored, style, j, &e) == LITRYN_OK);
                    if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                        inner = e.target;
                }
                litryn_authored_format_range *denied = NULL;
                CHECK(litryn_authored_paragraph_style_range_create(
                          litryn_allocator_system(), &request, last,
                          (litryn_authored_content_scope){
                              .content = inner, .records = 10000, .bytes = 1000000},
                          style, &denied, &cap, &work) == LITRYN_OK &&
                      !denied && cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
                bool changed;
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      changed);
                const size_t length = litryn_source_length(f.source);
                CHECK(length < sizeof(actual));
                CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, length,
                                         actual) == LITRYN_OK);
                actual[length] = 0;
                const char *old = strstr(source, "caption");
                CHECK(old);
                snprintf(expected, sizeof(expected), "%.*sbody%s", (int)(old - source), source,
                         old + 7);
                CHECK(!strcmp(actual, expected));
                litryn_authored_text_edit_plan *unchanged = plan;
                CHECK(litryn_authored_paragraph_style_range_plan(
                          litryn_allocator_system(), range, (const unsigned char *)"body", 4,
                          &unchanged, &disposition, &cap,
                          &work) == LITRYN_ERROR_REVISION_MISMATCH &&
                      unchanged == plan);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            litryn_authored_format_range_destroy(range);
            CHECK(!memory.live_count && !memory.metadata_error);
            litryn_command_binding_destroy(bound.result);
            destroy(&f);
        }
    return true;
}

/* A range in a \block body beside a heading: planned with its window, the heading is an
 * opaque neighbour, so deletion beside it plans alone; unwindowed, the whole paragraph is
 * projected and the heading refuses; a range from the heading into the paragraph refuses. */
static bool structure_neighbours(void)
{
#define SN_SOURCE "\\identity{\\block(b){\\heading{Head}\n\nab cd\n\nef gh}}"

    static const struct
    {
        const char *source, *from, *to; /* The range: from `from`'s end to `to`'s start. */
        bool windowed;
        litryn_authored_edit_capability capability;
        const char *expected;
    } rows[] = {
        {SN_SOURCE, "\n\na", " cd", false, LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE, NULL},
        {SN_SOURCE, "\n\na", " cd", true, LITRYN_AUTHORED_EDIT_CAPABLE,
         "\\identity{\\block(b){\\heading{Head}\n\na cd\n\nef gh}}"},
        {SN_SOURCE, "ab c", "\n\nef", true, LITRYN_AUTHORED_EDIT_CAPABLE,
         "\\identity{\\block(b){\\heading{Head}\n\nab c\n\nef gh}}"},
        /* A word after a space before the blank line: the space kept, the blank line too. */
        {SN_SOURCE, "ab ", "\n\nef", true, LITRYN_AUTHORED_EDIT_CAPABLE,
         "\\identity{\\block(b){\\heading{Head}\n\nab\\space{}\n\nef gh}}"},
        {SN_SOURCE, "ef g", "}}", true, LITRYN_AUTHORED_EDIT_CAPABLE,
         "\\identity{\\block(b){\\heading{Head}\n\nab cd\n\nef g}}"},
        /* Across a separator in a block, a range refuses as it does with no heading there. */
        {SN_SOURCE, "ab ", "f g", true, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, NULL},
        {"\\identity{\\block(b){ab cd\n\nef gh}}", "ab ", "f g", true,
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, NULL},
        /* From the heading's text into the paragraph: no one container holds the range. */
        {SN_SOURCE, "Hea", "b c", true, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, NULL},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        const char *source = rows[row].source;
        fixture f;
        litryn_command_report bound;
        litryn_content_binding body;
        litryn_authored_handle leaf;
        CHECK(bind_body(&f, source, 0, &bound, &body, &leaf));
        const char *from = strstr(source, rows[row].from), *to = strstr(source, rows[row].to);
        const size_t start = (size_t)(from - source) + strlen(rows[row].from);
        const size_t end = (size_t)(to - source);
        litryn_authored_handle first, last;
        CHECK(text_at(f.authored, body.reference.content, start, &first) &&
              text_at(f.authored, body.reference.content, end, &last));
        const litryn_authored_text_edit_request request = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = source_id,
            .expected_revision = 1,
            .expected_length = strlen(source),
            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
            .target = first,
            .selection = {.start = start,
                          .length = end - start,
                          .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        const litryn_authored_content_scope scope = {.content = body.reference.content,
                                                     .records = 100000,
                                                     .bytes = 1000000,
                                                     .windowed = rows[row].windowed,
                                                     .window_start = start,
                                                     .window_end = end};
        litryn_authored_format_range *range = NULL;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_content_format_range_create(litryn_allocator_system(), &request, last,
                                                          scope, &range, &capability,
                                                          &work) == LITRYN_OK);
        if (capability != rows[row].capability)
            fprintf(stderr, "structure_neighbours row %zu: capability %d\n", row, (int)capability);
        CHECK(capability == rows[row].capability && !range == !rows[row].expected);
        if (rows[row].expected)
        {
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            test_allocator_state memory = {0};
            if (litryn_authored_handle_equal(first, last))
            {
                CHECK(litryn_authored_content_text_plan_create(test_allocator_make(&memory),
                                                               &request, scope, &plan, &disposition,
                                                               &capability, &work) == LITRYN_OK);
            }
            else
            {
                CHECK(litryn_authored_range_delete_plan(test_allocator_make(&memory), range, &plan,
                                                        &disposition, &capability,
                                                        &work) == LITRYN_OK);
            }
            if (!plan)
                fprintf(stderr, "structure_neighbours row %zu: capability %d\n", row,
                        (int)capability);
            CHECK(plan && capability == LITRYN_AUTHORED_EDIT_CAPABLE);
            bool changed = false;
            CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                  changed);
            char actual[256] = {0};
            const size_t length = litryn_source_length(f.source);
            CHECK(length < sizeof(actual) &&
                  litryn_source_copy(f.source, 2, 0, length, actual) == LITRYN_OK);
            if (strcmp(actual, rows[row].expected))
                fprintf(stderr, "structure_neighbours row %zu: %s\n", row, actual);
            CHECK(!strcmp(actual, rows[row].expected));
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        litryn_authored_format_range_destroy(range);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    return true;
#undef SN_SOURCE
}

int main(void)
{
    if (!structure_neighbours())
        return 1;
    if (!paragraph_style_reference() || !paragraph_style_range() || !named_style_range())
        return 1;
#ifdef LITRYN_TEST_FORWARD_RANGE
    if (!cross_range_sources())
        return 1;
#endif
    /* Multiline literal payloads preserve actual line breaks without allowing
     * the clipboard text to become source commands or comments. */
    if (!scoped("\\identity{Old}", "A\nB", "\\identity{A\\newline{}B}", 0) ||
        !scoped("\\identity{Old}", "é\n 😀", "\\identity{é\\newline{}\\space{}😀}", 0) ||
        !partial("\\identity{AB}", 1, 0, "x\n\ny", "\\identity{Ax\\newline{}\\newline{}yB}") ||
        !partial("\\identity{A B}", 2, 0, "\nX", "\\identity{A\\space{}\\newline{}XB}") ||
        !partial("\\identity{A B}", 1, 0, "X\n", "\\identity{AX\\newline{}\\space{}B}"))
        return 1;
    if (!partial("\\identity{\\strong{A}B}", 1, 0, "\n", NULL))
        return 1;
    if (!scoped_hard_break_boundaries() || !selected_breaks())
        return 1;
    if (!vacant_scope())
        return 1;
    if (!construction() || !refusals() || !structures() || !scope_authority())
        return 1;
    for (unsigned mode = 0; mode < 3; ++mode)
        if (!scoped("Before.\n\n\\identity{First paragraph.}\n\nAfter.", "Changed * paragraph.",
                    "Before.\n\n\\identity{Changed * paragraph.}\n\nAfter.", mode))
            return 1;

    if (!scoped("\\identity{Old}", "é 😀", "\\identity{é 😀}", 0) ||
        !scoped("\\identity{Old}", "A\t B", "\\identity{A \\space{}B}", 0) ||
        !scoped("\\identity{Old}", "\\strong{not a command}",
                "\\identity{\\\\strong\\{not a command\\}}", 0) ||
        !scoped("\\identity{Old}", "-- {x}", "\\identity{-- \\{x\\}}", 0) ||
        !scoped("\xef\xbb\xbf-- hidden\xff\r\n\\identity{Old} --[[keep]]\r\n", "New",
                "\xef\xbb\xbf-- hidden\xff\r\n\\identity{New} --[[keep]]\r\n", 0) ||
        !scoped("\\identity{\\strong{Old}}", "New", "\\identity{\\strong{New}}", 0) ||
        !scoped("\\identity{\\format(font-size: 10pt){Old}}", "New",
                "\\identity{\\format(font-size: 10pt){New}}", 0))
        return 1;
    if (!partial("\\identity{First paragraph.}", 5, 0, "XYZ", "\\identity{FirstXYZ paragraph.}") ||
        !partial("\\identity{First paragraph.}", 6, 9, "section", "\\identity{First section.}") ||
        !partial("\\identity{ABCDE}", 2, 1, "", "\\identity{ABDE}") ||
        !partial("\\identity{A\\*B}", 1, 2, "é", "\\identity{AéB}") ||
        !partial("\\identity{AB}", 1, 0, "--{}", "\\identity{A--\\{\\}B}"))
        return 1;
    /* Hyphens are written as typed, `--` too, except a `--` that an edit leaves at a line's start,
     * a comment's opener: a backslash goes before it, taking in its retained hyphens. `\\-` is a
     * discretionary hyphen and `\\--` two hyphens; an edit that leaves no hyphen after the `\\-` of
     * a `\\--` respells its first hyphen as a plain one. */
    if (!partial("\\identity{a-.}", 2, 0, "-", "\\identity{a--.}") ||
        !partial("\\identity{x\n-.}", 3, 0, "-", "\\identity{x\n\\--.}") ||
        !partial("\\identity{x\n- y}", 3, 0, "-", "\\identity{x\n\\-- y}") ||
        !partial("\\identity{x\ny}", 2, 0, "-- ", "\\identity{x\n\\-- y}") ||
        !partial("\\identity{x\nz-- y}", 2, 1, "", "\\identity{x\n\\-- y}") ||
        !partial("\\identity{x\n\\-- y}", 4, 1, "", "\\identity{x\n- y}") ||
        !partial("\\identity{x\\--y}", 3, 0, "z", "\\identity{x-z-y}") ||
        !partial("\\identity{x\\---y}", 3, 1, "", "\\identity{x\\--y}"))
        return 1;
    if (!hyphen_edits_keep_text())
        return 1;
    /* Existing hard breaks stay native source atoms; ordinary edits on either
     * side and whole-atom removal remain inside the exact supplied Content. */
    if (!scoped("Before.\n\n\\identity{A\\newline{}B}\n\nAfter.", "Changed",
                "Before.\n\n\\identity{Changed}\n\nAfter.", 0) ||
        !partial("\\identity{A\\newline{}B}", 0, 1, "X", "\\identity{X\\newline{}B}") ||
        !partial("\\identity{A\\newline{}B}", 11, 1, "Y", "\\identity{A\\newline{}Y}") ||
        !partial("\\identity{A\\newline{}B}", 1, 10, "", "\\identity{AB}") ||
        !partial("\\identity{A\\newline{}B}", 1, 10, " ", "\\identity{A B}") ||
        !partial("\\identity{A\\newline{}\\newline{}B}", 21, 1, "Z",
                 "\\identity{A\\newline{}\\newline{}Z}") ||
        !partial("\\identity{é\\newline{}😀}", 12, 4, "X", "\\identity{é\\newline{}X}") ||
        !partial("\\identity{\\strong{A\\newline{}B}}", 11, 1, "Y",
                 "\\identity{\\strong{A\\newline{}Y}}"))
        return 1;
    puts("PASS: direct supplied Content forwarding and scoped whole-Text source planning");
    return 0;
}
