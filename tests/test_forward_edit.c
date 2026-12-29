#include "authored_edit.h"
#include "command_fixture.h"
#include "test_plan_source.h"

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

/* Use the page's writer at an exact stop of the supplied text. Each failure leaves no
 * plan or allocations and a retry on that allocator gives a complete batch. */
static bool typed_plan(const fixture *f, size_t at, const void *typed, size_t length,
                       test_allocator_state *memory, litryn_general_edit **out)
{
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(litryn_general_edit_plan(test_allocator_make(memory), f->source, revision, f->syntax, at,
                                   at, typed, length, LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                   LITRYN_AUTHORED_EDIT_LINE_LF, out) == LITRYN_OK);
    for (size_t i = 1; i <= memory->attempts; ++i)
    {
        test_allocator_state failing = {.fail_on_attempt = i};
        litryn_general_edit *candidate = *out;
        CHECK(litryn_general_edit_plan(
                  test_allocator_make(&failing), f->source, revision, f->syntax, at, at, typed,
                  length, LITRYN_GENERAL_EDIT_REPLACE, NULL, LITRYN_AUTHORED_EDIT_LINE_LF,
                  &candidate) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !candidate && !failing.live_count && !failing.metadata_error);
        failing.fail_on_attempt = 0;
        CHECK(litryn_general_edit_plan(test_allocator_make(&failing), f->source, revision,
                                       f->syntax, at, at, typed, length,
                                       LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                       LITRYN_AUTHORED_EDIT_LINE_LF, &candidate) == LITRYN_OK &&
              !!candidate == !!*out);
        litryn_general_edit_destroy(candidate);
        CHECK(!failing.live_count && !failing.metadata_error);
    }
    return true;
}

/* `typed` at the end of the text of the command the source gives it to. */
static bool scoped(const char *original, const char *typed, const char *expected, unsigned mode)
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
                                           .target = leaf};
    const litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection selection = {0};
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement measured;
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &capability, &measured) ==
              LITRYN_OK &&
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
        const litryn_result status =
            litryn_authored_content_text_query(&r, limited, &probe, &result, NULL);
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
    litryn_general_edit *plan = NULL;
    test_allocator_state state = {0};
    CHECK(typed_plan(&f, selection.start + selection.length, typed, strlen(typed), &state, &plan) &&
          plan);
    bool changed = false;
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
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
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &capability, NULL) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_general_edit_destroy(plan);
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
                                           .target = outside};
    litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection selection = {.start = 999};
    litryn_authored_edit_capability cap;
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY && selection.start == 999);
    r.target = leaf;
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_CAPABLE);
    scope.records = 1;
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL) ==
          LITRYN_ERROR_LIMIT);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    CHECK(bind_body(&f, "\\identity{Bad\xff}", 0, &bound, &body, &leaf));
    r = (litryn_authored_text_edit_request){.source = f.source,
                                            .syntax = f.syntax,
                                            .result = f.authored,
                                            .source_id = source_id,
                                            .expected_revision = 1,
                                            .expected_length = litryn_source_length(f.source),
                                            .target = leaf};
    scope = (litryn_authored_content_scope){
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_result malformed_status =
        litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL);
    /* A run of bytes no UTF-8 holds is one step of the forwarded text, which stays editable. */
    CHECK(malformed_status == LITRYN_OK && cap == LITRYN_AUTHORED_EDIT_CAPABLE);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    CHECK(bind_body(&f, "\\identity{A\n-- [hidden]\nB}", 0, &bound, &body, &leaf));
    r = (litryn_authored_text_edit_request){.source = f.source,
                                            .syntax = f.syntax,
                                            .result = f.authored,
                                            .source_id = source_id,
                                            .expected_revision = 1,
                                            .expected_length = litryn_source_length(f.source),
                                            .target = leaf};
    scope = (litryn_authored_content_scope){
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    /* A comment line inside the body's text is a hole in it: the text spans both sides
     * (EDITING "Comment lines in text"). */
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_CAPABLE && selection.start == 10 && selection.length == 15);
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
                                            .target = leaf};
    scope = (litryn_authored_content_scope){
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
    r.expected_revision = 2;
    CHECK(litryn_authored_content_text_query(&r, scope, &selection, &cap, NULL) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_command_binding_destroy(bound.result);
    destroy(&f);
    return true;
}

/* A soft hyphen inserted just before a hyphen would change both. Dropping it moves every
 * selection end at or after its end and leaves the places before it alone. */
static bool inserted_hyphen_places(void)
{
    fixture f = {0};
    CHECK(create(&f, "\\identity{a-b}", 0));
    const size_t at = sizeof("\\identity{a") - 1;
    const litryn_source_edit edit = {.start = at, .insert = "x\\-", .insert_length = 3};
    litryn_vector batch = {0};
    CHECK(litryn_vector_init(&batch, litryn_allocator_system(), sizeof(edit),
                             _Alignof(litryn_source_edit)) == LITRYN_OK &&
          litryn_vector_append(&batch, &edit, 1) == LITRYN_OK);
    size_t places[4] = {at, at + 1, at + 3, at + 4};
    CHECK(litryn_general_edit_hyphens(f.source, 1, f.syntax, &batch, places, 4) == LITRYN_OK);
    CHECK(batch.length == 1 && ((const litryn_source_edit *)batch.data)->insert_length == 1);
    CHECK(places[0] == at && places[1] == at + 1 && places[2] == at + 1 && places[3] == at + 2);
    litryn_vector_destroy(&batch);
    destroy(&f);
    return true;
}

/* Apply the page's final hyphen decision to the batch. The observation
 * below decodes the text independently. */
static bool apply_words(const fixture *f, const litryn_general_edit *plan,
                        const litryn_authored_edit_selection *envelope)
{
    const litryn_source_edit *edits;
    size_t count;
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(litryn_general_edit_batch(plan, f->source, &edits, &count) == LITRYN_OK && count);
    litryn_vector batch = {0};
    CHECK(litryn_vector_init(&batch, litryn_allocator_system(), sizeof(*edits),
                             _Alignof(litryn_source_edit)) == LITRYN_OK &&
          litryn_vector_append(&batch, edits, count) == LITRYN_OK);
    size_t caret = litryn_general_edit_post(plan).start;
    CHECK(litryn_general_edit_hyphens(f->source, revision, f->syntax, &batch, &caret, 1) ==
          LITRYN_OK);
    edits = batch.data;
    for (size_t i = 0; i < batch.length; ++i)
    {
        CHECK(edits[i].start >= envelope->start &&
              edits[i].start + edits[i].delete_length <= envelope->start + envelope->length);
    }
    CHECK(litryn_source_apply(f->source, revision, batch.data, batch.length) == LITRYN_OK);
    litryn_vector_destroy(&batch);
    return true;
}

/* `typed` `start` bytes into that text; `expected` NULL: it is refused. */
static bool typed_at(const char *original, size_t start, const char *typed, const char *expected)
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
                                           .target = leaf};
    litryn_authored_content_scope scope = {
        .content = body.reference.content, .records = 10000, .bytes = 1000000};
    litryn_authored_edit_selection envelope;
    litryn_authored_edit_capability cap;
    CHECK(litryn_authored_content_text_query(&r, scope, &envelope, &cap, NULL) == LITRYN_OK &&
          cap == LITRYN_AUTHORED_EDIT_CAPABLE);
    test_allocator_state a = {0};
    litryn_general_edit *plan = NULL;
    CHECK(start <= envelope.length &&
          typed_plan(&f, envelope.start + start, typed, strlen(typed), &a, &plan));
    if (!expected)
    {
        CHECK(!plan && !a.live_count && !a.metadata_error);
        CHECK(litryn_source_revision(f.source) == 1 &&
              litryn_source_length(f.source) == strlen(original));
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
        return true;
    }
    CHECK(plan);
    CHECK(apply_words(&f, plan, &envelope));
    unsigned char bytes[512];
    CHECK(strlen(expected) < sizeof(bytes));
    if (litryn_source_length(f.source) != strlen(expected) &&
        litryn_source_length(f.source) < sizeof(bytes) &&
        litryn_source_copy(f.source, litryn_source_revision(f.source), 0,
                           litryn_source_length(f.source), bytes) == LITRYN_OK)
        fprintf(stderr, "actual source: %.*s\n", (int)litryn_source_length(f.source), bytes);
    CHECK(litryn_source_length(f.source) == strlen(expected));
    CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, strlen(expected),
                             bytes) == LITRYN_OK &&
          !memcmp(bytes, expected, strlen(expected)));
    litryn_general_edit_destroy(plan);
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
        /* A caret never stands in an escape. */
        size_t from;
        do
        {
            from = NEXT() % (length + 1);
        } while (from < length && from && body[from - 1] == '\\');
        char payload[4];
        const size_t payload_length = 1 + NEXT() % 3;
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
                                               .target = leaf};
        const litryn_authored_content_scope scope = {
            .content = content.reference.content, .records = 10000, .bytes = 1000000};
        litryn_authored_edit_selection envelope;
        litryn_authored_edit_capability cap;
        CHECK(litryn_authored_content_text_query(&r, scope, &envelope, &cap, NULL) == LITRYN_OK);
        litryn_general_edit *plan = NULL;
        const size_t at = envelope.start + from;
        CHECK(cap == LITRYN_AUTHORED_EDIT_CAPABLE && from <= envelope.length);
        CHECK(litryn_general_edit_plan(litryn_allocator_system(), f.source, r.expected_revision,
                                       f.syntax, at, at, payload, payload_length,
                                       LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                       LITRYN_AUTHORED_EDIT_LINE_LF, &plan) == LITRYN_OK);
        if (!plan)
        {
            ++refused;
            litryn_general_edit_destroy(plan);
            litryn_command_binding_destroy(bound.result);
            destroy(&f);
            continue;
        }
        ++planned;
        CHECK(apply_words(&f, plan, &envelope));
        litryn_general_edit_destroy(plan);
        char after[128];
        const size_t after_length = litryn_source_length(f.source);
        CHECK(after_length < sizeof(after));
        CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, after_length,
                                 after) == LITRYN_OK);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
        after[after_length] = '\0';
        /* The expected text: before, with the payload at the caret. */
        char expected[128];
        size_t n = 0;
        memcpy(expected, before, before_at[from]);
        n = before_at[from];
        /* A typed hyphen stands in place of the soft one right before it. */
        if (n && before[n - 1] == '~' && payload[0] == '-')
            --n;
        for (size_t k = 0; k < payload_length; ++k)
            expected[n++] = payload[k];
        memcpy(expected + n, before + before_at[from], before_length - before_at[from]);
        n += before_length - before_at[from];
        char actual[256];
        size_t actual_length = 0;
        CHECK(bind_body(&f, after, 0, &bound, &content, &leaf));
        CHECK(engine_text(&f, &content, actual, &actual_length));
        if (actual_length != n || memcmp(actual, expected, n))
            fprintf(stderr, "hyphen edit [%s] %zu <- \"%.*s\": [%s] shows \"%.*s\", not \"%.*s\"\n",
                    original, from, (int)payload_length, payload, after, (int)actual_length, actual,
                    (int)n, expected);
        CHECK(actual_length == n && !memcmp(actual, expected, n));
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    CHECK(planned > refused);
    printf("PASS hyphen edits keep their text: planned=%zu refused=%zu\n", planned, refused);
    return true;
}

/* The call written at the source byte `position` among the children of `content`. */
static bool call_at(const litryn_authored_result *result, litryn_authored_handle content,
                    size_t position, litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, content, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info call;
        litryn_authored_origin whole;
        CHECK(litryn_authored_result_child(result, content, i, &child) == LITRYN_OK);
        CHECK(litryn_authored_result_node(result, child, &call) == LITRYN_OK);
        CHECK(litryn_edit_node_whole(result, child, &whole) == LITRYN_OK);
        if (call.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && whole.start == position)
        {
            *out = child;
            return true;
        }
    }
    return false;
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

/* The marker is owned by the Content the call was given, never its neighbour's. */
static bool scope_authority(void)
{
    const char original[] = "\\identity{A\n\n\\blankline\n\nB}\n\n\\readonly{CD}";
    const size_t at = (size_t)(strstr(original, "\\blankline") - original);
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        litryn_command_report bound;
        litryn_content_binding body;
        litryn_authored_handle leaf;
        litryn_authored_handle marker;
        litryn_authored_handle other;
        CHECK(bind_body(&f, original, mode, &bound, &body, &leaf));
        CHECK(call_at(f.authored, body.reference.content, at, &marker));
        CHECK(content_at(f.authored, litryn_authored_result_root(f.authored), strlen(original) - 2,
                         &other));
        CHECK(!litryn_authored_handle_equal(other, body.reference.content));
        const litryn_authored_text_edit_request request = {.source = f.source,
                                                           .syntax = f.syntax,
                                                           .result = f.authored,
                                                           .source_id = source_id,
                                                           .expected_revision =
                                                               litryn_source_revision(f.source),
                                                           .expected_length = strlen(original),
                                                           .target = marker};
        litryn_authored_content_scope scope = {
            .content = body.reference.content, .records = 100000, .bytes = 1000000};
        size_t start = 0;
        size_t end = 0;
        bool held = false;
        litryn_authored_edit_measurement work = {0};
        litryn_authored_edit_capability cap = LITRYN_AUTHORED_EDIT_CAPABLE;
        CHECK(litryn_edit_content_interior(&request, scope, true, &start, &end, &work, &cap) ==
                  LITRYN_OK &&
              cap == LITRYN_AUTHORED_EDIT_CAPABLE && start == strcspn(original, "{") + 1 &&
              end == strcspn(original, "}"));
        /* The marker is the middle child of this Content. Inspecting the
         * Content, its middle child and the marker itself suffices. */
        litryn_authored_content_scope close = scope;
        close.records = 3;
        litryn_authored_edit_measurement read = {0};
        CHECK(litryn_edit_scoped_owner(&request, close, &read, &held) == LITRYN_OK && held &&
              read.authored_records_inspected == close.records);
        close.records = read.authored_records_inspected - 1;
        read = (litryn_authored_edit_measurement){0};
        CHECK(litryn_edit_scoped_owner(&request, close, &read, &held) == LITRYN_ERROR_LIMIT);
        CHECK(litryn_edit_scoped_owner(&request, scope, &work, &held) == LITRYN_OK && held);
        for (size_t limit = 0; limit < 2; ++limit)
        {
            litryn_authored_content_scope limited = scope;
            if (limit)
                limited.bytes = strlen(original) - 1;
            else
                limited.records = 1;
            CHECK(litryn_edit_content_interior(&request, limited, true, &start, &end, &work,
                                               &cap) == LITRYN_ERROR_LIMIT);
        }
        scope.content = other;
        CHECK(litryn_edit_scoped_owner(&request, scope, &work, &held) == LITRYN_OK && !held);
        litryn_command_binding_destroy(bound.result);
        destroy(&f);
    }
    return true;
}

int main(void)
{
    /* Multiline literal payloads preserve actual line breaks without allowing
     * the clipboard text to become source commands or comments. */
    if (!scoped("\\identity{Old}", "A\nB", "\\identity{OldA\\newline()B}", 0) ||
        !scoped("\\identity{Old}", "é\n 😀", "\\identity{Oldé\\newline\\space😀}", 0) ||
        !typed_at("\\identity{AB}", 1, "x\n\ny", "\\identity{Ax\\newline\\newline()yB}"))
        return 1;
    if (!construction() || !refusals() || !scope_authority())
        return 1;
    for (unsigned mode = 0; mode < 3; ++mode)
        if (!scoped("Before.\n\n\\identity{First paragraph.}\n\nAfter.", "Changed * paragraph.",
                    "Before.\n\n\\identity{First paragraph.Changed * paragraph.}\n\nAfter.", mode))
            return 1;

    if (!scoped("\\identity{Old}", "é 😀", "\\identity{Oldé 😀}", 0) ||
        !scoped("\\identity{Old}", "A\t B", "\\identity{OldA \\space()B}", 0) ||
        !scoped("\\identity{Old}", "\\strong{not a command}",
                "\\identity{Old\\\\strong\\{not a command\\}}", 0) ||
        !scoped("\\identity{Old}", "-- {x}", "\\identity{Old-- \\{x\\}}", 0) ||
        !scoped("\xef\xbb\xbf-- hidden\xff\r\n\\identity{Old} --[[keep]]\r\n", "New",
                "\xef\xbb\xbf-- hidden\xff\r\n\\identity{OldNew} --[[keep]]\r\n", 0) ||
        !scoped("\\identity{\\strong{Old}}", "New", "\\identity{\\strong{OldNew}}", 0) ||
        !scoped("\\identity{\\format(font-size: 10pt){Old}}", "New",
                "\\identity{\\format(font-size: 10pt){OldNew}}", 0))
        return 1;
    if (!typed_at("\\identity{First paragraph.}", 5, "XYZ", "\\identity{FirstXYZ paragraph.}") ||
        !typed_at("\\identity{A\\*B}", 3, "é", "\\identity{A\\*éB}") ||
        !typed_at("\\identity{AB}", 1, "--{}", "\\identity{A--\\{\\}B}"))
        return 1;
    /* Hyphens are written as typed, `--` too, except a `--` that an edit leaves at a line's start
     * with a space or nothing after it, a comment's opener: a backslash goes before it, taking in
     * its retained hyphens. `\\-` is a
     * discretionary hyphen and `\\--` two hyphens; an edit that leaves no hyphen after the `\\-` of
     * a `\\--` respells its first hyphen as a plain one. */
    if (!typed_at("\\identity{a-.}", 2, "-", "\\identity{a--.}") ||
        !typed_at("\\identity{x\n-.}", 3, "-", "\\identity{x\n--.}") ||
        !typed_at("\\identity{x\n- y}", 3, "-", "\\identity{x\n\\-- y}") ||
        !typed_at("\\identity{x\ny}", 2, "-- ", "\\identity{x\n\\-- y}") ||
        !typed_at("\\identity{x\\--y}", 3, "z", "\\identity{x-z-y}"))
        return 1;
    if (!inserted_hyphen_places() || !hyphen_edits_keep_text())
        return 1;
    /* Existing hard breaks stay native source atoms: text typed on either side stays inside the
     * exact supplied Content. */
    if (!scoped("Before.\n\n\\identity{A\\newline()B}\n\nAfter.", "Changed",
                "Before.\n\n\\identity{A\\newline()BChanged}\n\nAfter.", 0) ||
        !typed_at("\\identity{A\\newline()B}", 0, "X", "\\identity{XA\\newline()B}") ||
        !typed_at("\\identity{A\\newline()B}", 11, "Y", "\\identity{A\\newline()YB}") ||
        !typed_at("\\identity{A\\newline()\\newline()B}", 21, "Z",
                  "\\identity{A\\newline()\\newline()ZB}") ||
        !typed_at("\\identity{é\\newline()😀}", 12, "X", "\\identity{é\\newline()X😀}") ||
        !typed_at("\\identity{\\strong{A\\newline()B}}", 11, "Y",
                  "\\identity{\\strong{A\\newline()YB}}"))
        return 1;
    puts("PASS: direct supplied Content forwarding and typing in its text");
    return 0;
}
