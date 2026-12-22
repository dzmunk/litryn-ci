#include "authored_check.h"
#include "authored_profile.h"
#include "authored_update.h"
#include "syntax_evidence.h"
#include "test.h"

#include "litryn/change.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <stdlib.h>
#include <string.h>

#define SOURCE_ID UINT64_C(1016)
#define COUNT(values) (sizeof(values) / sizeof((values)[0]))
#define EXPLICIT_PREFIX "\\document\n\n"
#define EXPLICIT_SUFFIX "\n\n"

typedef struct profile_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} profile_fixture;

static void fixture_destroy(profile_fixture *fixture)
{
    litryn_authored_sidecar_destroy(fixture->sidecar);
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (profile_fixture){0};
}

static bool fixture_build(profile_fixture *fixture, const void *bytes, size_t length, bool reusable)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (profile_fixture){0};
    CHECK(litryn_source_create(allocator, bytes, length, &fixture->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens, 1) ==
          LITRYN_OK);
    if (reusable)
    {
        CHECK(litryn_authored_update_initialize(allocator, fixture->source, fixture->syntax,
                                                (litryn_source_id){SOURCE_ID}, &fixture->authored,
                                                &fixture->sidecar, NULL) == LITRYN_OK);
    }
    else
    {
        CHECK(litryn_authored_lower_full(allocator, fixture->source, fixture->syntax,
                                         (litryn_source_id){SOURCE_ID},
                                         &fixture->authored) == LITRYN_OK);
    }
    CHECK(litryn_authored_result_check(fixture->authored) == LITRYN_OK);
    return true;
}

static bool fixture_build_fragmented(profile_fixture *fixture)
{
    const char before[] = "\\format(font-weight: 700){old}\n";
    const char replacement[] = "text";
    const litryn_allocator allocator = litryn_allocator_system();
    const litryn_source_edit edit = {26, 3, replacement, sizeof(replacement) - 1};
    *fixture = (profile_fixture){0};
    CHECK(litryn_source_create(allocator, before, sizeof(before) - 1, &fixture->source) ==
          LITRYN_OK);
    CHECK(litryn_source_apply(fixture->source, 1, &edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens, 2) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, fixture->source, fixture->syntax,
                                     (litryn_source_id){SOURCE_ID},
                                     &fixture->authored) == LITRYN_OK);
    return true;
}

static bool make_wrapped(const char *body, bool configured_root, char **out, size_t *out_length)
{
    const size_t body_length = strlen(body);
    const size_t prefix_length = configured_root ? sizeof(EXPLICIT_PREFIX) - 1 : 0;
    const size_t suffix_length = configured_root ? sizeof(EXPLICIT_SUFFIX) - 1 : 0;
    CHECK(body_length <= SIZE_MAX - prefix_length &&
          body_length + prefix_length <= SIZE_MAX - suffix_length);
    const size_t length = prefix_length + body_length + suffix_length;
    char *bytes = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length == 0 ? 1 : length, 1,
                          (void **)&bytes) == LITRYN_OK);
    if (prefix_length != 0)
    {
        memcpy(bytes, EXPLICIT_PREFIX, prefix_length);
    }
    memcpy(bytes + prefix_length, body, body_length);
    if (suffix_length != 0)
    {
        memcpy(bytes + prefix_length + body_length, EXPLICIT_SUFFIX, suffix_length);
    }
    *out = bytes;
    *out_length = length;
    return true;
}

static void destroy_wrapped(char *bytes, size_t length)
{
    litryn_deallocate(litryn_allocator_system(), bytes, length == 0 ? 1 : length, 1);
}

static bool whole_origin(const litryn_authored_result *result, litryn_authored_handle node,
                         litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, node, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_origin(result, node, i, &origin) == LITRYN_OK);
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
            return true;
        }
    }
    return false;
}

static bool active_content(const profile_fixture *fixture, litryn_authored_handle *out)
{
    const litryn_authored_handle document = litryn_authored_result_root(fixture->authored);
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(fixture->authored, document, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.reference_count; ++i)
    {
        litryn_authored_reference reference;
        CHECK(litryn_authored_result_reference(fixture->authored, document, i, &reference) ==
              LITRYN_OK);
        if (reference.kind == LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT)
        {
            *out = reference.target;
            return true;
        }
    }
    return false;
}

static bool active_child(const profile_fixture *fixture, size_t index, litryn_authored_handle *out)
{
    litryn_authored_handle content;
    litryn_authored_node_info info;
    CHECK(active_content(fixture, &content));
    litryn_authored_configuration_info configuration;
    CHECK(litryn_authored_result_configuration(fixture->authored,
                                               litryn_authored_result_root(fixture->authored),
                                               &configuration) == LITRYN_OK);
    /* These fixtures put their optional configuration before the projected owners. */
    index += configuration.declaration_count;
    CHECK(litryn_authored_result_node(fixture->authored, content, &info) == LITRYN_OK &&
          index < info.child_count);
    CHECK(litryn_authored_result_child(fixture->authored, content, index, out) == LITRYN_OK);
    return true;
}

static bool find_node_at(const profile_fixture *fixture, litryn_authored_kind kind, size_t start,
                         litryn_authored_handle *out)
{
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(fixture->authored, &node);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_node(fixture->authored, node, &info) == LITRYN_OK);
        if (info.kind == kind && whole_origin(fixture->authored, node, &origin) &&
            origin.start == start)
        {
            *out = node;
            return true;
        }
    }
    return false;
}

static bool find_construct_at(const profile_fixture *fixture, size_t start,
                              litryn_authored_handle *out)
{
    return find_node_at(fixture, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, start, out);
}

static size_t count_core(const profile_fixture *fixture, litryn_authored_core_form core);

static bool source_equals(const litryn_source *source, const void *expected, size_t length)
{
    unsigned char bytes[256];
    if (litryn_source_length(source) != length)
    {
        unsigned char got[512] = {0};
        const size_t n = litryn_source_length(source) < sizeof(got) - 1
                             ? litryn_source_length(source)
                             : sizeof(got) - 1;
        (void)litryn_source_copy(source, litryn_source_revision(source), 0, n, got);
        fprintf(stderr, "SOURCE want [%.*s] got [%s]\n", (int)length, (const char *)expected,
                (const char *)got);
    }
    CHECK(length <= sizeof(bytes) && litryn_source_length(source) == length);
    CHECK(litryn_source_copy(source, litryn_source_revision(source), 0, length, bytes) ==
          LITRYN_OK);
    CHECK(memcmp(bytes, expected, length) == 0);
    return true;
}

static litryn_authored_profile_request profile_request(const profile_fixture *fixture,
                                                       litryn_authored_handle root)
{
    return (litryn_authored_profile_request){
        .source = fixture->source,
        .syntax = fixture->syntax,
        .result = fixture->authored,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(fixture->source),
        .expected_length = litryn_source_length(fixture->source),
        .root = root};
}

static bool project_with_allocator(const profile_fixture *fixture, litryn_authored_handle root,
                                   litryn_allocator allocator,
                                   litryn_authored_profile_projection **out)
{
    const litryn_authored_profile_request request = profile_request(fixture, root);
    CHECK(litryn_authored_profile_project_content(allocator, litryn_authored_handle_null(),
                                                  &request, out) == LITRYN_OK);
    return true;
}

static bool project(const profile_fixture *fixture, litryn_authored_handle root,
                    litryn_authored_profile_projection **out)
{
    return project_with_allocator(fixture, root, litryn_allocator_system(), out);
}

static bool context_at(const litryn_authored_profile_projection *projection, size_t index,
                       litryn_authored_profile_context *out)
{
    CHECK(litryn_authored_profile_projection_context(projection, index, out) == LITRYN_OK);
    return true;
}

static bool fragment_event(const litryn_authored_profile_projection *projection, size_t ordinal,
                           litryn_authored_profile_event *out_event,
                           litryn_authored_text_fragment *out_fragment)
{
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(projection); ++i)
    {
        litryn_authored_profile_event event;
        CHECK(litryn_authored_profile_projection_event(projection, i, &event) == LITRYN_OK);
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        if (ordinal == 0)
        {
            CHECK(litryn_authored_profile_projection_fragment(projection, i, out_fragment) ==
                  LITRYN_OK);
            *out_event = event;
            return true;
        }
        --ordinal;
    }
    return false;
}

static size_t substring(const char *source, const char *needle)
{
    const char *found = strstr(source, needle);
    return found == NULL ? SIZE_MAX : (size_t)(found - source);
}

static bool expect_mark(litryn_authored_profile_mark mark, litryn_authored_profile_mark_value value,
                        bool supplied, size_t supplier_start, size_t supplier_length)
{
    CHECK(mark.value == value && mark.has_supplier == supplied);
    if (supplied)
    {
        CHECK(litryn_authored_handle_is_valid(mark.supplier));
        if (mark.origin.start != supplier_start || mark.origin.length != supplier_length)
            fprintf(stderr, "MARK want %zu+%zu got %zu+%zu\n", supplier_start, supplier_length,
                    mark.origin.start, mark.origin.length);
        CHECK(mark.origin.source_entry == 0 && mark.origin.start == supplier_start &&
              mark.origin.length == supplier_length);
    }
    else
    {
        CHECK(!litryn_authored_handle_is_valid(mark.supplier));
    }
    return true;
}

static bool expect_fragment(const litryn_authored_profile_projection *projection, size_t ordinal,
                            litryn_authored_text_fragment_kind kind, size_t start, size_t length,
                            litryn_authored_profile_mark_value strong,
                            litryn_authored_profile_mark_value emphasis)
{
    litryn_authored_profile_event event;
    litryn_authored_text_fragment fragment;
    litryn_authored_profile_context context;
    CHECK(fragment_event(projection, ordinal, &event, &fragment));
    if (fragment.origin.start != start || fragment.origin.length != length)
        fprintf(stderr, "FRAGMENT want %zu+%zu got %zu+%zu\n", start, length, fragment.origin.start,
                fragment.origin.length);
    CHECK(fragment.kind == kind && fragment.origin.source_entry == 0 &&
          fragment.origin.start == start && fragment.origin.length == length);
    CHECK(context_at(projection, event.context, &context));
    CHECK(context.effective_strong.value == strong && context.effective_emphasis.value == emphasis);
    return true;
}

static bool basic_profile_variant(bool configured_root, bool reusable)
{
    const char body[] = "\\format(font-weight: 700, italic: false){text}\n";
    char *bytes;
    size_t length;
    CHECK(make_wrapped(body, configured_root, &bytes, &length));
    const size_t base = configured_root ? sizeof(EXPLICIT_PREFIX) - 1 : 0;
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, bytes, length, reusable));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, base, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
          LITRYN_AUTHORED_PROFILE_VALID);
    CHECK(litryn_authored_profile_projection_block_count(projection) == 1 &&
          litryn_authored_profile_projection_context_count(projection) == 1 &&
          litryn_authored_profile_projection_event_count(projection) == 3);
    litryn_authored_profile_block block;
    CHECK(litryn_authored_profile_projection_block(projection, 0, &block) == LITRYN_OK &&
          block.kind == LITRYN_AUTHORED_PROFILE_ROOT_STYLE && !block.has_empty_insertion);
    litryn_authored_profile_context context;
    CHECK(context_at(projection, 0, &context));
    CHECK(context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE &&
          context.parent == LITRYN_AUTHORED_PROFILE_INDEX_NONE && context.has_whole_origin &&
          context.has_open_origin && context.has_close_origin);
    CHECK(expect_mark(context.local_strong, LITRYN_AUTHORED_PROFILE_MARK_TRUE, true,
                      base + substring(body, "700"), 3));
    CHECK(expect_mark(context.local_emphasis, LITRYN_AUTHORED_PROFILE_MARK_FALSE, true,
                      base + substring(body, "false"), 5));
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          base + substring(body, "text"), 4, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_FALSE));
    const litryn_authored_profile_measurement measurement =
        litryn_authored_profile_projection_measurement(projection);
    CHECK(measurement.fragments_projected == 1 && measurement.maximum_depth == 1 &&
          measurement.live_bytes != 0);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    destroy_wrapped(bytes, length);
    return true;
}

static bool basic_profile_cases(void)
{
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        for (size_t reusable = 0; reusable < 2; ++reusable)
        {
            CHECK(basic_profile_variant(configured_root != 0, reusable != 0));
        }
    }
    return true;
}

static bool nested_override_variant(bool configured_root)
{
    const char body[] =
        "\\format(font-weight: 700){outer \\format(font-weight: 400){inner} tail}\n";
    char *bytes;
    size_t length;
    CHECK(make_wrapped(body, configured_root, &bytes, &length));
    const size_t base = configured_root ? sizeof(EXPLICIT_PREFIX) - 1 : 0;
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, bytes, length, true));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, base, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
          LITRYN_AUTHORED_PROFILE_VALID);
    CHECK(litryn_authored_profile_projection_context_count(projection) == 2 &&
          litryn_authored_profile_projection_event_count(projection) == 7);
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          base + substring(body, "outer"), 6, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          base + substring(body, "inner"), 5, LITRYN_AUTHORED_PROFILE_MARK_FALSE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 2, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          base + substring(body, " tail"), 5, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_authored_profile_context outer;
    litryn_authored_profile_context inner;
    CHECK(context_at(projection, 0, &outer) && context_at(projection, 1, &inner));
    CHECK(expect_mark(outer.effective_strong, LITRYN_AUTHORED_PROFILE_MARK_TRUE, true,
                      base + substring(body, "700"), 3));
    CHECK(expect_mark(inner.effective_strong, LITRYN_AUTHORED_PROFILE_MARK_FALSE, true,
                      base + substring(body, "400"), 3));
    CHECK(inner.parent == 0);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    destroy_wrapped(bytes, length);
    return true;
}

static bool formatting_override_case(const char *body, size_t expected_contexts,
                                     litryn_authored_profile_mark_value first,
                                     litryn_authored_profile_mark_value middle,
                                     litryn_authored_profile_mark_value last)
{
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, body, strlen(body), false));
    litryn_authored_handle root;
    CHECK(active_child(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID &&
          litryn_authored_profile_projection_context_count(projection) == expected_contexts);
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, substring(body, "a "),
                          2, first, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, substring(body, "b"),
                          1, middle, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 2, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, substring(body, " c"),
                          2, last, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    for (size_t i = 0; i < litryn_authored_profile_projection_context_count(projection); ++i)
    {
        litryn_authored_profile_context context;
        CHECK(context_at(projection, i, &context));
        if (context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG)
        {
            CHECK(context.local_strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
                  context.local_strong.has_supplier && context.has_whole_origin &&
                  context.local_strong.origin.start == context.whole_origin.start &&
                  context.local_strong.origin.length == context.whole_origin.length &&
                  context.local_strong.origin.role == context.whole_origin.role);
        }
    }
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

static bool nested_mark_cases(void)
{
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        CHECK(nested_override_variant(configured_root != 0));
    }
    CHECK(formatting_override_case(
        "\\format(font-weight: 400){a \\strong{b} c}\n", 3, LITRYN_AUTHORED_PROFILE_MARK_FALSE,
        LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_FALSE));
    CHECK(formatting_override_case(
        "\\strong{a \\format(font-weight: 400){b} c}\n", 3, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
        LITRYN_AUTHORED_PROFILE_MARK_FALSE, LITRYN_AUTHORED_PROFILE_MARK_TRUE));
    /* Any weight from 1 to 1000 (LANGUAGE §6): strong from 700, the weight \\strong sets. */
    CHECK(formatting_override_case(
        "\\format(font-weight: 620){a \\strong{b} c}\n", 3, LITRYN_AUTHORED_PROFILE_MARK_FALSE,
        LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_FALSE));
    CHECK(formatting_override_case("\\format(font-weight: 900){a \\format(font-weight: 1){b} c}\n",
                                   3, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                                   LITRYN_AUTHORED_PROFILE_MARK_FALSE,
                                   LITRYN_AUTHORED_PROFILE_MARK_TRUE));
    CHECK(formatting_override_case(
        "\\format(font-weight: 699){a \\format(font-weight: 1000){b} c}\n", 3,
        LITRYN_AUTHORED_PROFILE_MARK_FALSE, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
        LITRYN_AUTHORED_PROFILE_MARK_FALSE));

    const char independent[] = "\\format(font-weight: 700){a \\format(italic: true){b} c}\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, independent, sizeof(independent) - 1, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          substring(independent, "a "), 2, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          substring(independent, "b"), 1, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE));
    CHECK(expect_fragment(projection, 2, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                          substring(independent, " c"), 2, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    const char combined[] = "\\format(font-weight: 700, italic: true){text}\n";
    CHECK(fixture_build(&fixture, combined, sizeof(combined) - 1, false));
    CHECK(find_construct_at(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    litryn_authored_profile_context context;
    CHECK(context_at(projection, 0, &context));
    CHECK(context.local_strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.local_emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.local_strong.has_supplier && context.local_emphasis.has_supplier &&
          context.local_strong.origin.start == substring(combined, "700") &&
          context.local_emphasis.origin.start == substring(combined, "true){text}"));
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    const char explicit_emphasis[] = "a \\emph{b} c\n";
    CHECK(fixture_build(&fixture, explicit_emphasis, sizeof(explicit_emphasis) - 1, false));
    CHECK(active_child(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(expect_fragment(
        projection, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, substring(explicit_emphasis, "b"), 1,
        LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED, LITRYN_AUTHORED_PROFILE_MARK_TRUE));
    CHECK(context_at(projection, 1, &context));
    CHECK(context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS &&
          context.local_emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.local_emphasis.has_supplier && context.has_whole_origin &&
          context.local_emphasis.origin.start == context.whole_origin.start &&
          context.local_emphasis.origin.length == context.whole_origin.length &&
          context.local_emphasis.origin.role == context.whole_origin.role);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    const char strike[] = "a \\strike{b} c\n";
    CHECK(fixture_build(&fixture, strike, sizeof(strike) - 1, false));
    CHECK(active_child(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(context_at(projection, 1, &context));
    CHECK(context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE &&
          context.local_strike.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.effective_strike.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.local_strike.has_supplier && context.has_whole_origin &&
          context.local_strike.origin.start == context.whole_origin.start &&
          context.local_strike.origin.length == context.whole_origin.length &&
          context.local_strike.origin.role == context.whole_origin.role);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    /* An underline inside a strike: its own mark, the strike's inherited, neither the other. */
    const char underline[] = "a \\strike{\\underline{b}} c\n";
    CHECK(fixture_build(&fixture, underline, sizeof(underline) - 1, false));
    CHECK(active_child(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(context_at(projection, 2, &context));
    CHECK(context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE &&
          context.local_underline.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.effective_underline.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.local_strike.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          context.effective_strike.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          context.local_underline.has_supplier && context.has_whole_origin &&
          context.local_underline.origin.start == context.whole_origin.start &&
          context.local_underline.origin.length == context.whole_origin.length &&
          context.whole_origin.start == substring(underline, "\\underline"));
    CHECK(context_at(projection, 1, &context));
    CHECK(context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE &&
          context.effective_underline.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    const char omitted[] = "\\format{text}\n";
    CHECK(fixture_build(&fixture, omitted, sizeof(omitted) - 1, false));
    CHECK(find_construct_at(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(context_at(projection, 0, &context));
    CHECK(context.local_strong.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          context.local_emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          context.local_strike.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          !context.local_strong.has_supplier && !context.local_emphasis.has_supplier &&
          !context.local_strike.has_supplier);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

static bool neutral_prefix_witness(void)
{
    const char body[] = "\\format{foo}\\format(font-weight: 700){bar}baz\n";
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        char *source;
        size_t length;
        CHECK(make_wrapped(body, configured_root != 0, &source, &length));
        const size_t base = configured_root != 0 ? sizeof(EXPLICIT_PREFIX) - 1 : 0;
        profile_fixture fixture;
        CHECK(fixture_build(&fixture, source, length, false));
        CHECK(count_core(&fixture, LITRYN_AUTHORED_CORE_STYLE) == 2);
        litryn_authored_handle paragraph;
        CHECK(active_child(&fixture, 0, &paragraph));
        litryn_authored_profile_projection *projection = NULL;
        CHECK(project(&fixture, paragraph, &projection));
        CHECK(litryn_authored_profile_projection_block_count(projection) == 1 &&
              litryn_authored_profile_projection_context_count(projection) == 3);
        CHECK(expect_fragment(
            projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, base + substring(body, "foo"), 3,
            LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        CHECK(expect_fragment(projection, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES,
                              base + substring(body, "bar"), 3, LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                              LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        CHECK(expect_fragment(
            projection, 2, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, base + substring(body, "baz"), 3,
            LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        litryn_authored_profile_projection_destroy(projection);
        fixture_destroy(&fixture);
        destroy_wrapped(source, length);
    }
    return true;
}

static bool whitespace_and_empty_cases(void)
{
    const char body[] = "\\format(font-weight: 700){ a\r\n\\* }\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, body, sizeof(body) - 1, false));
    litryn_authored_handle style;
    CHECK(find_construct_at(&fixture, 0, &style));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, style, &projection));
    const size_t open = substring(body, "{");
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, open + 1, 2,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 1, LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE, open + 3, 2,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 2, LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION, open + 5, 2,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_fragment(projection, 3, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, open + 7, 1,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    const struct
    {
        const char *source;
        size_t newline_start;
        size_t newline_length;
    } newline_cases[] = {
        {"\\format{a\nb}\n", 9, 1}, {"\\format{a\r\nb}\n", 9, 2}, {"\\format{a\rb}\r", 9, 1}};

    for (size_t i = 0; i < COUNT(newline_cases); ++i)
    {
        CHECK(fixture_build(&fixture, newline_cases[i].source, strlen(newline_cases[i].source),
                            false));
        CHECK(find_construct_at(&fixture, 0, &style));
        CHECK(project(&fixture, style, &projection));
        CHECK(litryn_authored_profile_projection_disposition(projection) ==
                  LITRYN_AUTHORED_PROFILE_VALID &&
              litryn_authored_profile_projection_measurement(projection).fragments_projected == 3);
        CHECK(expect_fragment(projection, 1, LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE,
                              newline_cases[i].newline_start, newline_cases[i].newline_length,
                              LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                              LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        litryn_authored_profile_projection_destroy(projection);
        fixture_destroy(&fixture);
    }

    const struct
    {
        const char *source;
        size_t blocks;
        size_t fragments;
    } style_cases[] = {{"\\format{}\n", 0, 0},
                       {"\\format{\n}\n", 0, 1},
                       {"\\format{\n-- comment\n}\n", 0, 2},
                       {"\\format{   }\n", 0, 1}};

    for (size_t i = 0; i < COUNT(style_cases); ++i)
    {
        CHECK(fixture_build(&fixture, style_cases[i].source, strlen(style_cases[i].source), false));
        CHECK(find_construct_at(&fixture, 0, &style));
        CHECK(project(&fixture, style, &projection));
        CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID);
        CHECK(litryn_authored_profile_projection_block_count(projection) == style_cases[i].blocks);
        CHECK(litryn_authored_profile_projection_measurement(projection).fragments_projected ==
              style_cases[i].fragments);
        CHECK(litryn_authored_profile_projection_context_count(projection) == 1);
        CHECK(litryn_authored_profile_projection_event_count(projection) ==
              style_cases[i].fragments + 2);
        litryn_authored_profile_projection_destroy(projection);
        fixture_destroy(&fixture);
    }

    const char inline_empty[] = "x \\format{} y\n";
    CHECK(fixture_build(&fixture, inline_empty, sizeof(inline_empty) - 1, false));
    litryn_authored_handle paragraph;
    CHECK(active_child(&fixture, 0, &paragraph));
    CHECK(project(&fixture, paragraph, &projection));
    CHECK(litryn_authored_profile_projection_block_count(projection) == 1 &&
          litryn_authored_profile_projection_context_count(projection) == 2 &&
          litryn_authored_profile_projection_measurement(projection).fragments_projected == 2);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);

    const char nested_empty[] = "\\format{\\format{}}\n";
    CHECK(fixture_build(&fixture, nested_empty, sizeof(nested_empty) - 1, false));
    CHECK(find_construct_at(&fixture, 0, &style));
    CHECK(project(&fixture, style, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID &&
          litryn_authored_profile_projection_block_count(projection) == 0 &&
          litryn_authored_profile_projection_context_count(projection) == 2 &&
          litryn_authored_profile_projection_event_count(projection) == 4 &&
          litryn_authored_profile_projection_measurement(projection).fragments_projected == 0);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

typedef struct rejection_case
{
    const char *source;
    size_t start;
    litryn_authored_profile_disposition disposition;
    litryn_authored_profile_reason reason;
} rejection_case;

static bool expect_rejection(const rejection_case *test)
{
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, test->source, strlen(test->source), false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, test->start, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    if (litryn_authored_profile_projection_disposition(projection) != test->disposition ||
        litryn_authored_profile_projection_reason(projection) != test->reason)
        fprintf(stderr, "profile refusal [%s]: %d/%d expected %d/%d\n", test->source,
                (int)litryn_authored_profile_projection_disposition(projection),
                (int)litryn_authored_profile_projection_reason(projection), (int)test->disposition,
                (int)test->reason);
    CHECK(litryn_authored_profile_projection_disposition(projection) == test->disposition &&
          litryn_authored_profile_projection_reason(projection) == test->reason &&
          litryn_authored_profile_projection_block_count(projection) == 0 &&
          litryn_authored_profile_projection_context_count(projection) == 0 &&
          litryn_authored_profile_projection_event_count(projection) == 0);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

static bool rejection_cases(void)
{
    const rejection_case cases[] = {
        {"\\format(true){x}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_POSITIONAL_ARGUMENT},
        {"\\format(font-weight: 700, font-weight: 400){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_DUPLICATE_PROPERTY},
        {"\\format(font-weight: true){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE},
        {"\\format(font-weight: 1001){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE},
        {"\\format(font-weight: 0){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE},
        {"\\format(font-weight: 0700){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE},
        {"\\format(font-weight: 600.5){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE},
        {"\\format(italic: 1){x}\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE},
        {"\\format(font-weight: heavy){x}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_COMPUTED_PROPERTY},
        {"\\format(font-weight: \\lua{return true}){x}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_COMPUTED_PROPERTY},
        {"\\format(color: red){x}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNKNOWN_PROPERTY},
        {"\\paragraph(style: body){x}\n", 0, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
         LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND},
        /* One body: {B} is text beside the format in the root paragraph (LANGUAGE §12). */
        {"\\format{A}{B}\n", 0, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
         LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT},
        {"\\format\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_MISSING_BODY},
        {"\\format{x \\lua{return 1}}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"\\paragraph{x \\lua{return 1}}\n", 0, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
         LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND},
        {"\\format{\n\\unknown\n}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"\\format{\n\\tokens(x: 1)\n}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"\\format{\n\\include(\"x\")\n}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"\\format{\n\\lua{return generated}\n}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"\\format{\\unknown{}}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"\\format{\\strong{bad\n\n", 0, LITRYN_AUTHORED_PROFILE_REJECTED,
         LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE},
        {"\\vendor.format{x}\n", 0, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
         LITRYN_AUTHORED_PROFILE_REASON_QUALIFIED_NAME},
        {"\\format{x \\paragraph{} y}\n", 0, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
         LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT},
        {"x \\format{y} z\n", 2, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
         LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        CHECK(expect_rejection(&cases[i]));
    }
    return true;
}

static size_t count_core(const profile_fixture *fixture, litryn_authored_core_form core)
{
    size_t count = 0;
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(fixture->authored, &node);)
    {
        litryn_authored_node_info info;
        litryn_authored_construct_info construct;
        if (litryn_authored_result_node(fixture->authored, node, &info) == LITRYN_OK &&
            info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            litryn_authored_result_construct(fixture->authored, node, &construct) == LITRYN_OK &&
            construct.core_form == core)
        {
            ++count;
        }
    }
    return count;
}

static bool note_forms(void)
{
    const char text[] = "A\\footnote{Here.} B\\endnote{There.} C\\footnote{Again.}\n\n\\endnotes()";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, text, sizeof(text) - 1, false));
    CHECK(count_core(&fixture, LITRYN_AUTHORED_CORE_FOOTNOTE) == 2);
    CHECK(count_core(&fixture, LITRYN_AUTHORED_CORE_ENDNOTE) == 1);
    CHECK(count_core(&fixture, LITRYN_AUTHORED_CORE_ENDNOTES) == 1);
    fixture_destroy(&fixture);
    return true;
}

static bool grammar_counterexamples(void)
{
    const char intraword[] = "foo@style(font-weight: 700){bar}baz\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, intraword, sizeof(intraword) - 1, false));
    CHECK(count_core(&fixture, LITRYN_AUTHORED_CORE_STYLE) == 0);
    fixture_destroy(&fixture);

    const char triple[] = "***text***\n";
    CHECK(fixture_build(&fixture, triple, sizeof(triple) - 1, false));
    CHECK(count_core(&fixture, LITRYN_AUTHORED_CORE_STYLE) == 0);
    litryn_authored_handle paragraph;
    CHECK(active_child(&fixture, 0, &paragraph));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, paragraph, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID &&
          litryn_authored_profile_projection_context_count(projection) == 1 &&
          litryn_authored_profile_projection_measurement(projection).fragments_projected == 1);
    litryn_authored_profile_context context;
    CHECK(context_at(projection, 0, &context));
    CHECK(context.effective_strong.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          context.effective_emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          context.effective_strike.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

static bool unrelated_unsupported_owner(void)
{
    const char source[] = "plain\n\n\\tokens(x: 1)\n\n\\unknown{}\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_authored_handle paragraph;
    CHECK(active_child(&fixture, 0, &paragraph));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, paragraph, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID &&
          litryn_authored_profile_projection_block_count(projection) == 1);
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 0, 5,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

#include "test_profile_check.h"

static bool incremental_projection_case(void)
{
    const char before[] = "\\format(font-weight: 400){old}\n";
    const char after[] = "\\format(font-weight: 700){new}\n";
    profile_fixture current;
    CHECK(fixture_build(&current, before, sizeof(before) - 1, true));
    litryn_authored_handle old_root;
    CHECK(find_construct_at(&current, 0, &old_root));
    litryn_authored_profile_projection *old_projection = NULL;
    CHECK(project(&current, old_root, &old_projection));

    const litryn_source_edit edits[] = {{21, 3, "700", 3}, {26, 3, "new", 3}};
    const litryn_text_change changes[] = {{21, 3, 3}, {26, 3, 3}};
    const litryn_text_transition transition = {
        1, 2, sizeof(before) - 1, sizeof(after) - 1, changes, COUNT(changes)};
    CHECK(litryn_source_apply(current.source, 1, edits, COUNT(edits)) == LITRYN_OK);
    CHECK(source_equals(current.source, after, sizeof(after) - 1));
    CHECK(litryn_token_stream_update(current.tokens, current.source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(current.syntax, current.source, current.tokens,
                                              &transition, &evidence) == LITRYN_OK);
    litryn_authored_result *new_authored = NULL;
    litryn_authored_sidecar *new_sidecar = NULL;
    CHECK(litryn_authored_update(current.authored, current.sidecar, current.source, current.syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                 &new_authored, &new_sidecar, NULL) == LITRYN_OK);
    litryn_syntax_evidence_destroy(evidence);

    profile_fixture oracle = {.source = current.source};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_token_stream_create(allocator, &oracle.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &oracle.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(oracle.tokens, oracle.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(oracle.syntax, oracle.source, oracle.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, oracle.source, oracle.syntax,
                                     (litryn_source_id){SOURCE_ID}, &oracle.authored) == LITRYN_OK);
    profile_fixture next = {current.source, current.tokens, current.syntax, new_authored,
                            new_sidecar};
    bool authored_equal = false;
    CHECK(litryn_authored_result_equal(next.authored, oracle.authored, &authored_equal) ==
              LITRYN_OK &&
          authored_equal);
    litryn_authored_handle new_root;
    litryn_authored_handle oracle_root;
    CHECK(find_construct_at(&next, 0, &new_root) && find_construct_at(&oracle, 0, &oracle_root));
    litryn_authored_profile_projection *new_projection = NULL;
    litryn_authored_profile_projection *oracle_projection = NULL;
    CHECK(project(&next, new_root, &new_projection) &&
          project(&oracle, oracle_root, &oracle_projection));
    CHECK(test_profile_projections_equal(new_projection, oracle_projection));
    CHECK(expect_fragment(new_projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 26, 3,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));

    litryn_authored_profile_context old_context;
    CHECK(context_at(old_projection, 0, &old_context));
    CHECK(old_context.effective_strong.value == LITRYN_AUTHORED_PROFILE_MARK_FALSE &&
          old_context.effective_strong.origin.start == 21);
    litryn_authored_profile_projection_destroy(old_projection);
    litryn_authored_sidecar_destroy(current.sidecar);
    litryn_authored_result_destroy(current.authored);
    current.sidecar = NULL;
    current.authored = NULL;
    litryn_authored_profile_projection_destroy(new_projection);
    litryn_authored_profile_projection_destroy(oracle_projection);
    oracle.source = NULL;
    fixture_destroy(&oracle);
    fixture_destroy(&next);
    return true;
}

static bool detached_frontend_lifetime(void)
{
    const char source[] = "\\format(font-weight: 700){text}\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    litryn_syntax_tree_destroy(fixture.syntax);
    litryn_token_stream_destroy(fixture.tokens);
    litryn_source_destroy(fixture.source);
    fixture.syntax = NULL;
    fixture.tokens = NULL;
    fixture.source = NULL;
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 26, 4,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

static bool failure_atomicity(void)
{
    const char source[] =
        "\\format(font-weight: 700){   a \\format(italic: false){b} \\strong{ c } d   }\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    const litryn_authored_profile_request request = profile_request(&fixture, root);
    test_allocator_state successful = {0};
    litryn_authored_profile_projection *projection = NULL;
    CHECK(litryn_authored_profile_project_content(test_allocator_make(&successful),
                                                  litryn_authored_handle_null(), &request,
                                                  &projection) == LITRYN_OK);
    const size_t attempts = successful.attempts;
    litryn_authored_profile_projection_destroy(projection);
    CHECK(attempts >= 4 && successful.live_count == 0 &&
          successful.allocations == successful.deallocations && !successful.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        projection = (litryn_authored_profile_projection *)(uintptr_t)1;
        CHECK(litryn_authored_profile_project_content(test_allocator_make(&state),
                                                      litryn_authored_handle_null(), &request,
                                                      &projection) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(projection == (litryn_authored_profile_projection *)(uintptr_t)1 &&
              state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_authored_profile_project_content(test_allocator_make(&state),
                                                      litryn_authored_handle_null(), &request,
                                                      &projection) == LITRYN_OK);
        litryn_authored_profile_projection_destroy(projection);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
    }
    fixture_destroy(&fixture);
    return true;
}

static bool association_and_compaction(void)
{
    const char source[] = "\\blankline()\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    litryn_authored_profile_request request = profile_request(&fixture, root);
    litryn_authored_profile_projection *projection = NULL;
    CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                  litryn_authored_handle_null(), &request,
                                                  &projection) == LITRYN_OK);
    CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);
    litryn_authored_profile_block block;
    CHECK(litryn_authored_profile_projection_block(projection, 0, &block) == LITRYN_OK &&
          block.empty_insertion.start == 0);
    litryn_authored_profile_projection_destroy(projection);

    projection = (litryn_authored_profile_projection *)(uintptr_t)1;
    request.expected_revision = 2;
    CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                  litryn_authored_handle_null(), &request,
                                                  &projection) == LITRYN_ERROR_REVISION_MISMATCH &&
          projection == (litryn_authored_profile_projection *)(uintptr_t)1);
    request = profile_request(&fixture, root);
    ++request.expected_length;
    CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                  litryn_authored_handle_null(), &request,
                                                  &projection) == LITRYN_ERROR_INVALID_ARGUMENT &&
          projection == (litryn_authored_profile_projection *)(uintptr_t)1);
    request = profile_request(&fixture, root);
    ++request.source_id.value;
    CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                  litryn_authored_handle_null(), &request,
                                                  &projection) == LITRYN_ERROR_INVALID_ARGUMENT &&
          projection == (litryn_authored_profile_projection *)(uintptr_t)1);
    fixture_destroy(&fixture);

    CHECK(fixture_build_fragmented(&fixture));
    CHECK(find_construct_at(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 26, 4,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(litryn_source_compact(fixture.source, 2) == LITRYN_OK);
    CHECK(expect_fragment(projection, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 26, 4,
                          LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                          LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_authored_profile_projection_destroy(projection);
    CHECK(project(&fixture, root, &projection));
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return true;
}

static bool deep_and_wide_projection(void)
{
    const size_t depth = 16;
    const char open[] = "\\format(font-weight: 700){";
    const size_t open_length = sizeof(open) - 1;
    const size_t length = depth * (open_length + 1) + 2;
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
    size_t cursor = 0;
    for (size_t i = 0; i < depth; ++i)
    {
        memcpy(source + cursor, open, open_length);
        cursor += open_length;
    }
    source[cursor++] = 'x';
    for (size_t i = 0; i < depth; ++i)
    {
        source[cursor++] = '}';
    }
    source[cursor++] = '\n';
    CHECK(cursor == length);
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, length, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    const litryn_authored_profile_measurement measurement =
        litryn_authored_profile_projection_measurement(projection);
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID &&
          litryn_authored_profile_projection_context_count(projection) == depth &&
          measurement.maximum_depth == depth && measurement.fragments_projected == 1);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, length, 1);

    const size_t limit_depth = 40;
    const size_t limit_length = limit_depth * (open_length + 1) + 2;
    CHECK(litryn_allocate(litryn_allocator_system(), limit_length, 1, (void **)&source) ==
          LITRYN_OK);
    cursor = 0;
    for (size_t i = 0; i < limit_depth; ++i)
    {
        memcpy(source + cursor, open, open_length);
        cursor += open_length;
    }
    source[cursor++] = 'x';
    for (size_t i = 0; i < limit_depth; ++i)
    {
        source[cursor++] = '}';
    }
    source[cursor++] = '\n';
    CHECK(cursor == limit_length);
    CHECK(fixture_build(&fixture, source, limit_length, false));
    CHECK(find_construct_at(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_REJECTED &&
          litryn_authored_profile_projection_reason(projection) ==
              LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, limit_length, 1);

    const size_t adjacent = 100;
    const size_t item_length = sizeof(" \\format{x}") - 1;
    const size_t wide_length = 1 + adjacent * item_length + 1;
    CHECK(litryn_allocate(litryn_allocator_system(), wide_length, 1, (void **)&source) ==
          LITRYN_OK);
    cursor = 0;
    source[cursor++] = 'x';
    for (size_t i = 0; i < adjacent; ++i)
    {
        memcpy(source + cursor, " \\format{x}", item_length);
        cursor += item_length;
    }
    source[cursor++] = '\n';
    CHECK(fixture_build(&fixture, source, wide_length, false));
    CHECK(active_child(&fixture, 0, &root));
    CHECK(project(&fixture, root, &projection));
    CHECK(litryn_authored_profile_projection_disposition(projection) ==
              LITRYN_AUTHORED_PROFILE_VALID &&
          litryn_authored_profile_projection_context_count(projection) == adjacent + 1 &&
          litryn_authored_profile_projection_measurement(projection).fragments_projected ==
              adjacent * 2);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, wide_length, 1);
    return true;
}

static bool selected_owner_locality(void)
{
    const size_t counts[] = {1000, 8000, 32000};
    size_t maximum_authored = 0;
    size_t maximum_syntax = 0;
    for (size_t c = 0; c < COUNT(counts); ++c)
    {
        const size_t paragraph_bytes = sizeof("word\n\n") - 1;
        CHECK(counts[c] <= SIZE_MAX / paragraph_bytes);
        const size_t length = counts[c] * paragraph_bytes;
        char *source = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
        for (size_t i = 0; i < counts[c]; ++i)
        {
            memcpy(source + i * paragraph_bytes, "word\n\n", paragraph_bytes);
        }
        profile_fixture fixture;
        CHECK(fixture_build(&fixture, source, length, false));
        litryn_authored_handle root;
        CHECK(active_child(&fixture, counts[c] / 2, &root));
        litryn_authored_profile_projection *projection = NULL;
        CHECK(project(&fixture, root, &projection));
        const litryn_authored_profile_measurement measurement =
            litryn_authored_profile_projection_measurement(projection);
        CHECK(measurement.fragments_projected == 1 && measurement.contexts_created == 1 &&
              measurement.authored_records_inspected <= 20 &&
              measurement.syntax_records_inspected <= 64 &&
              measurement.source_bytes_inspected == 2);
        if (measurement.authored_records_inspected > maximum_authored)
        {
            maximum_authored = measurement.authored_records_inspected;
        }
        if (measurement.syntax_records_inspected > maximum_syntax)
        {
            maximum_syntax = measurement.syntax_records_inspected;
        }
        printf("profile locality paragraphs=%zu authored=%zu syntax=%zu live=%zu\n", counts[c],
               measurement.authored_records_inspected, measurement.syntax_records_inspected,
               measurement.live_bytes);
        litryn_authored_profile_projection_destroy(projection);
        fixture_destroy(&fixture);
        litryn_deallocate(litryn_allocator_system(), source, length, 1);
    }
    CHECK(maximum_authored <= 20 && maximum_syntax <= 64);
    return true;
}

static bool long_text_projection(void)
{
    const size_t text_length = 128u * 1024u;
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), text_length + 1, 1, (void **)&source) ==
          LITRYN_OK);
    memset(source, 'a', text_length);
    source[text_length] = '\n';
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, text_length + 1, false));
    litryn_authored_handle root;
    CHECK(active_child(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    const litryn_authored_profile_measurement measurement =
        litryn_authored_profile_projection_measurement(projection);
    CHECK(measurement.fragments_projected == 1 && measurement.events_created == 1 &&
          measurement.source_bytes_inspected == 2 && measurement.live_bytes < 4096);
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, text_length + 1, 1);
    return true;
}

static bool profile_value_negative_control(void)
{
    const char source[] = "\\format(font-weight: 400){text}\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    litryn_authored_profile_context context;
    CHECK(context_at(projection, 0, &context));
    const bool matched = context.effective_strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE;
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return matched;
}

static bool profile_origin_negative_control(void)
{
    const char source[] = "\\format(font-weight: 700){text}\n";
    profile_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_authored_handle root;
    CHECK(find_construct_at(&fixture, 0, &root));
    litryn_authored_profile_projection *projection = NULL;
    CHECK(project(&fixture, root, &projection));
    litryn_authored_profile_context context;
    CHECK(context_at(projection, 0, &context));
    const bool matched = context.effective_strong.origin.start == 17;
    litryn_authored_profile_projection_destroy(projection);
    fixture_destroy(&fixture);
    return matched;
}

/* Explicit Content projection is a query for inline flow; it does not invent
 * a CST Paragraph or authorize its enclosing command. */
static bool inline_content_projection(void)
{
    const struct
    {
        const char *source;
        bool valid;
        size_t blocks;
    } cases[] = {{"\\block(p){A \\strong{B}}", true, 1},
                 {"\\block(p){}", true, 0},
                 {"\\block(p){A", false, 0},
                 {"\\block(p){A \\unknown{B}}", false, 0}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        profile_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source), false));
        litryn_authored_handle style;
        CHECK(find_construct_at(&f, 0, &style));
        litryn_authored_node_info node;
        CHECK(litryn_authored_result_node(f.authored, style, &node) == LITRYN_OK);
        litryn_authored_handle body = litryn_authored_handle_null();
        for (size_t j = 0; j < node.entry_count; ++j)
        {
            litryn_authored_entry e;
            CHECK(litryn_authored_result_entry(f.authored, style, j, &e) == LITRYN_OK);
            if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                body = e.target;
        }
        CHECK(litryn_authored_handle_is_valid(body));
        const litryn_authored_profile_request request = profile_request(&f, body);
        litryn_authored_profile_projection *p = NULL;
        CHECK(litryn_authored_profile_project_content(litryn_allocator_system(), body, &request,
                                                      &p) == LITRYN_OK);
        if ((litryn_authored_profile_projection_disposition(p) == LITRYN_AUTHORED_PROFILE_VALID) !=
            cases[i].valid)
            fprintf(stderr, "opaque_structure_window case %zu\n", i);
        CHECK((litryn_authored_profile_projection_disposition(p) ==
               LITRYN_AUTHORED_PROFILE_VALID) == cases[i].valid);
        CHECK(litryn_authored_profile_projection_block_count(p) == cases[i].blocks);
        if (cases[i].blocks)
        {
            litryn_authored_profile_block b;
            CHECK(litryn_authored_profile_projection_block(p, 0, &b) == LITRYN_OK);
            CHECK(b.kind == LITRYN_AUTHORED_PROFILE_ROOT_CONTENT &&
                  litryn_authored_handle_equal(b.owner, body) &&
                  litryn_authored_handle_equal(b.content, body) &&
                  !litryn_authored_handle_is_valid(b.paragraph));
        }
        litryn_authored_profile_projection_destroy(p);
        fixture_destroy(&f);
    }
    return true;
}

/* A range's projection: block structure (a heading, list, table, figure, listing, note or nested
 * block) that a separator parts from the window is an opaque neighbour, never projected, so a
 * paragraph beside a heading, list or table in a \block is planned alone; structure the window
 * reaches, or not parted by a separator, still refuses. */
static bool opaque_structure_window(void)
{
    static const struct
    {
        const char *source, *from, *to; /* The window: from `from`'s first byte to `to`'s last. */
        bool valid, inside; /* inside: the window reaches structure, whose text is projected. */
    } cases[] = {
        {"\\block(b){\\heading{Head}\n\nab cd\n\nef}", NULL, NULL, false, false},
        {"\\block(b){\\heading{Head}\n\nab cd\n\nef}", "b c", "b c", true, false},
        {"\\block(b){\\heading{Head}\n\nab cd\n\nef}", "cd", "ef", true, false},
        /* Text containers the window reaches are projected as containers of their text. */
        {"\\block(b){\\heading{Head}\n\nab cd\n\nef}", "ead", "ab", true, true},
        {"\\block(b){\\heading{Head}\n\nab cd\n\nef}", "ead", "ead", true, true},
        {"\\block(b){\\heading{Head}\nab cd}", "b c", "b c", true, true},
        {"\\block(b){ab\n\n\\list{\\item{one}}\n\n\\table{\\row{x | y}}\n\ncd}", "ab", "ab", true,
         false},
        {"\\block(b){ab\n\n\\list{\\item{one}}\n\n\\table{\\row{x | y}}\n\ncd}", "cd", "cd", true,
         false},
        {"\\block(b){ab\n\n\\list{\\item{one}}\n\n\\table{\\row{x | y}}\n\ncd}", "ne", "ne", true,
         true},
        {"\\block(b){ab\n\n\\list{\\item{one}}\n\n\\table{\\row{x | y}}\n\ncd}", "ab", "cd", false,
         true},
        {"\\block(b){ab\n\n\\block(c){\\heading{H}}\n\ncd}", "cd", "cd", true, false},
        {"\\block(b){ab\n\n\\figure{\\caption{cap}}\n\ncd}", "cd", "cd", true, false},
        {"\\block(b){ab\n\n\\figure{\\caption{cap}}\n\ncd}", "cap", "cap", true, true},
        {"\\block(b){ab\n\n\\verbatim{x y}\n\ncd}", "ab", "ab", true, false},
        /* What is no text container still refuses where the window reaches it. */
        {"\\block(b){ab\n\n\\verbatim{x y}\n\ncd}", "x y", "x y", false, true},
        {"\\block(b){ab\\footnote{n}\n\ncd}", "cd", "cd", true, false},
        /* A note's mark or a \\ref beside the window: one atom of its paragraph's flow. */
        {"\\block(b){ab\\footnote{n}\n\ncd}", "ab", "ab", true, false},
        {"\\block(b){ab\\ref(t) c\n\ncd}", "ab", "ab", true, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        const char *source = cases[i].source;
        profile_fixture f;
        CHECK(fixture_build(&f, source, strlen(source), false));
        litryn_authored_handle paragraph;
        CHECK(active_child(&f, 0, &paragraph));
        litryn_authored_profile_request request = profile_request(&f, paragraph);
        if (cases[i].from)
        {
            request.windowed = true;
            request.window_start = (size_t)(strstr(source, cases[i].from) - source);
            request.window_end =
                (size_t)(strstr(source, cases[i].to) - source) + strlen(cases[i].to);
        }
        litryn_authored_profile_projection *p = NULL;
        CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                      litryn_authored_handle_null(), &request,
                                                      &p) == LITRYN_OK);
        if ((litryn_authored_profile_projection_disposition(p) == LITRYN_AUTHORED_PROFILE_VALID) !=
            cases[i].valid)
            fprintf(stderr, "opaque_structure_window: case %zu\n", i);
        CHECK((litryn_authored_profile_projection_disposition(p) ==
               LITRYN_AUTHORED_PROFILE_VALID) == cases[i].valid);
        /* An opaque neighbour's text is never an event: every fragment lies outside structure. */
        for (size_t e = 0; cases[i].valid && !cases[i].inside &&
                           e < litryn_authored_profile_projection_event_count(p);
             ++e)
        {
            litryn_authored_profile_event event;
            litryn_authored_text_fragment fragment;
            CHECK(litryn_authored_profile_projection_event(p, e, &event) == LITRYN_OK);
            if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
                continue;
            CHECK(litryn_authored_result_text_fragment(f.authored, event.owner, event.fragment,
                                                       &fragment) == LITRYN_OK);
            const char *structure[] = {"Head", "one", "x | y", "{H}", "cap", "{x y}", "{n}"};
            for (size_t s = 0; s < COUNT(structure); ++s)
            {
                const char *at = strstr(source, structure[s]);
                CHECK(!at ||
                      fragment.origin.start + fragment.origin.length <= (size_t)(at - source) ||
                      fragment.origin.start >= (size_t)(at - source) + strlen(structure[s]));
            }
        }
        litryn_authored_profile_projection_destroy(p);
        fixture_destroy(&f);
    }
    return true;
}

static bool all_tests(void)
{
    printf("Restricted editing profile projection\n");
    CHECK(inline_content_projection());
    CHECK(basic_profile_cases());
    CHECK(nested_mark_cases());
    CHECK(neutral_prefix_witness());
    CHECK(whitespace_and_empty_cases());
    CHECK(rejection_cases());
    CHECK(note_forms());
    CHECK(grammar_counterexamples());
    CHECK(unrelated_unsupported_owner());
    CHECK(incremental_projection_case());
    CHECK(detached_frontend_lifetime());
    CHECK(failure_atomicity());
    CHECK(association_and_compaction());
    CHECK(deep_and_wide_projection());
    CHECK(selected_owner_locality());
    CHECK(long_text_projection());
    CHECK(opaque_structure_window());
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--mark-value-negative-control") == 0)
    {
        return profile_value_negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--supplier-origin-negative-control") == 0)
    {
        return profile_origin_negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc != 1)
    {
        return EXIT_FAILURE;
    }
    return all_tests() ? EXIT_SUCCESS : EXIT_FAILURE;
}
