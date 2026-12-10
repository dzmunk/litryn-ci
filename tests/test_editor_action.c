#include "authored_check.h"
#include "editor_action.h"
#include "editor_view_persistent.h"
#include "source_internal.h"
#include "test.h"
#include "test_editor_view_check.h"
#include "test_syntax_check.h"

#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SOURCE_ID UINT64_C(11104)
#define COUNT(values) (sizeof(values) / sizeof((values)[0]))

typedef struct action_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
    litryn_editor_view *view;
} action_fixture;

typedef struct expected_edit
{
    size_t start;
    size_t removed;
    const char *inserted;
    size_t inserted_length;
} expected_edit;

static void fixture_destroy(action_fixture *fixture)
{
    litryn_editor_view_destroy(fixture->view);
    litryn_authored_sidecar_destroy(fixture->sidecar);
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (action_fixture){0};
}

static bool fixture_make_view(action_fixture *fixture)
{
    const litryn_editor_view_request request = {
        fixture->source,
        fixture->syntax,
        fixture->authored,
        {SOURCE_ID},
        litryn_source_revision(fixture->source),
        litryn_source_length(fixture->source),
    };
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, &fixture->view) ==
          LITRYN_OK);
    return true;
}

static bool fixture_build_source_allocator(action_fixture *fixture, const void *bytes,
                                           size_t length, litryn_allocator source_allocator)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (action_fixture){0};
    CHECK(litryn_source_create(source_allocator, bytes, length, &fixture->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens, 1) ==
          LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, fixture->source, fixture->syntax,
                                            (litryn_source_id){SOURCE_ID}, &fixture->authored,
                                            &fixture->sidecar, NULL) == LITRYN_OK);
    CHECK(fixture_make_view(fixture));
    return true;
}

static bool fixture_build(action_fixture *fixture, const void *bytes, size_t length)
{
    return fixture_build_source_allocator(fixture, bytes, length, litryn_allocator_system());
}

static bool fixture_build_flat(action_fixture *fixture, const void *bytes, size_t length)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (action_fixture){0};
    CHECK(litryn_source_create(allocator, bytes, length, &fixture->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens, 1) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, fixture->source, fixture->syntax,
                                     (litryn_source_id){SOURCE_ID},
                                     &fixture->authored) == LITRYN_OK);
    CHECK(fixture_make_view(fixture));
    return true;
}

static bool source_equals(const action_fixture *fixture, const void *expected, size_t length)
{
    unsigned char *actual = NULL;
    CHECK(litryn_source_length(fixture->source) == length);
    if (length != 0)
    {
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&actual) == LITRYN_OK);
        CHECK(litryn_source_copy(fixture->source, litryn_source_revision(fixture->source), 0,
                                 length, actual) == LITRYN_OK);
    }
    const bool equal = length == 0 || memcmp(actual, expected, length) == 0;
    litryn_deallocate(litryn_allocator_system(), actual, length, 1);
    CHECK(equal);
    return true;
}

static bool oracle_equal(const action_fixture *fixture, const void *bytes, size_t length)
{
    const litryn_allocator allocator = litryn_allocator_system();
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    bool equal = false;
    const litryn_u64 revision = litryn_source_revision(fixture->source);
    CHECK(source_equals(fixture, bytes, length));
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, fixture->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, fixture->source, tokens, revision) == LITRYN_OK);
    CHECK(litryn_token_stream_count(tokens) == litryn_token_stream_count(fixture->tokens));
    for (size_t i = 0; i < litryn_token_stream_count(tokens); ++i)
    {
        litryn_token left;
        litryn_token right;
        CHECK(litryn_token_stream_get(tokens, i, &left) == LITRYN_OK);
        CHECK(litryn_token_stream_get(fixture->tokens, i, &right) == LITRYN_OK);
        CHECK(left.kind == right.kind && left.punctuation == right.punctuation &&
              left.start == right.start && left.length == right.length);
    }
    CHECK(test_syntax_equal(syntax, fixture->syntax));
    CHECK(test_syntax_check(fixture->syntax, fixture->source, fixture->tokens, bytes, length));
    CHECK(litryn_authored_lower_full(allocator, fixture->source, syntax,
                                     (litryn_source_id){SOURCE_ID}, &authored) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(fixture->authored, authored, &equal) == LITRYN_OK && equal);
    litryn_editor_view *full_view = NULL;
    const litryn_editor_view_request full_request = {fixture->source, syntax,   authored,
                                                     {SOURCE_ID},     revision, length};
    CHECK(litryn_editor_view_create(allocator, &full_request, &full_view) == LITRYN_OK);
    CHECK(editor_views_equal(fixture->view, full_view, fixture->authored, authored, fixture->source,
                             (litryn_source_id){SOURCE_ID}));
    litryn_editor_view_destroy(full_view);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    return true;
}

static litryn_editor_action_request insert_request(const action_fixture *fixture,
                                                   litryn_editor_visual_target target,
                                                   const void *bytes, size_t length)
{
    const litryn_editor_action_request request = {
        fixture->source,
        fixture->syntax,
        fixture->authored,
        fixture->view,
        {SOURCE_ID},
        litryn_source_revision(fixture->source),
        litryn_source_length(fixture->source),
        target,
        LITRYN_EDITOR_ACTION_INSERT_LITERAL,
        LITRYN_AUTHORED_EDIT_LINE_LF,
        {.insert_literal = {bytes, length}},
    };
    return request;
}

static litryn_editor_action_request break_request(const action_fixture *fixture,
                                                  litryn_editor_visual_target target,
                                                  litryn_authored_edit_line_ending ending)
{
    const litryn_editor_action_request request = {
        fixture->source,
        fixture->syntax,
        fixture->authored,
        fixture->view,
        {SOURCE_ID},
        litryn_source_revision(fixture->source),
        litryn_source_length(fixture->source),
        target,
        LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK,
        ending,
        {.paragraph_break = ending},
    };
    return request;
}

static bool create_plan(litryn_allocator allocator, const litryn_editor_action_request *request,
                        litryn_authored_text_edit_plan **out_plan,
                        litryn_editor_action_resolution *out_resolution,
                        litryn_editor_action_measurement *out_measurement)
{
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK;
    litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    CHECK(litryn_editor_action_plan_create(allocator, request, out_plan, &disposition, &capability,
                                           &edit_capability, out_resolution,
                                           out_measurement) == LITRYN_OK);
    CHECK(*out_plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_EDITOR_ACTION_CAPABLE &&
          edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE && out_resolution->has_source_caret);
    return true;
}

static bool expect_edits(const litryn_authored_text_edit_plan *plan, const expected_edit *expected,
                         size_t count)
{
    CHECK(litryn_authored_text_edit_plan_edit_count(plan) == count);
    size_t footprint_start = SIZE_MAX;
    size_t footprint_length = SIZE_MAX;
    CHECK(litryn_authored_text_edit_plan_footprint(plan, &footprint_start, &footprint_length) ==
          LITRYN_OK);
    if (count == 1 &&
        (footprint_start != expected[0].start || footprint_length != expected[0].removed))
        fprintf(stderr, "footprint actual=%zu/%zu expected=%zu/%zu\n", footprint_start,
                footprint_length, expected[0].start, expected[0].removed);
    CHECK(count != 1 ||
          (footprint_start == expected[0].start && footprint_length == expected[0].removed));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_source_edit edit;
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edit) == LITRYN_OK);
        CHECK(edit.start == expected[i].start && edit.delete_length == expected[i].removed &&
              edit.insert_length == expected[i].inserted_length);
        CHECK(edit.insert_length == 0 ||
              memcmp(edit.insert, expected[i].inserted, edit.insert_length) == 0);
    }
    return true;
}

static bool apply_roundtrip(action_fixture *fixture, litryn_authored_text_edit_plan *plan,
                            const void *expected, size_t expected_length,
                            litryn_editor_visual_target expected_target,
                            litryn_authored_edit_caret *out_post,
                            litryn_authored_update_reason *out_update_reason,
                            litryn_editor_caret_location_measurement *out_location_measurement)
{
    litryn_text_transition transition;
    litryn_authored_edit_caret post;
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *authored = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement update_measurement;
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK);
    CHECK(transition.old_revision + 1 == transition.new_revision && transition.count != 0 &&
          transition.new_length == expected_length);
    CHECK(litryn_authored_text_edit_plan_apply(plan, fixture->source, &changed) == LITRYN_OK &&
          changed);
    CHECK(litryn_token_stream_update(fixture->tokens, fixture->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(fixture->syntax, fixture->source, fixture->tokens,
                                              &transition, &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(fixture->authored, fixture->sidecar, fixture->source,
                                 fixture->syntax, (litryn_source_id){SOURCE_ID}, &transition,
                                 evidence, &authored, &sidecar, &update_measurement) == LITRYN_OK);
    litryn_editor_view_destroy(fixture->view);
    fixture->view = NULL;
    litryn_authored_sidecar_destroy(fixture->sidecar);
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_evidence_destroy(evidence);
    fixture->authored = authored;
    fixture->sidecar = sidecar;
    CHECK(fixture_make_view(fixture));
    CHECK(oracle_equal(fixture, expected, expected_length));

    litryn_editor_caret_location_disposition location = LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND;
    litryn_editor_caret_location_reason reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NO_BLOCK;
    litryn_editor_visual_target target = {0};
    litryn_editor_caret_location_measurement location_measurement;
    if (expected_target.kind == LITRYN_EDITOR_VISUAL_PARAGRAPH_START)
    {
        litryn_authored_edit_post_selection tagged;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &tagged) == LITRYN_OK &&
              tagged.kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START);
        const litryn_authored_text_edit_request request = {
            .source = fixture->source,
            .syntax = fixture->syntax,
            .result = fixture->authored,
            .source_id = {SOURCE_ID},
            .expected_revision = litryn_source_revision(fixture->source),
            .expected_length = litryn_source_length(fixture->source)};
        litryn_authored_paragraph_gap gap;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement measurement;
        CHECK(litryn_authored_paragraph_gap_query(&request, true, tagged.start, &gap, &capability,
                                                  &measurement) == LITRYN_OK &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE && gap.position == expected_target.index);
        location_measurement = (litryn_editor_caret_location_measurement){0};
    }
    else
    {
        CHECK(litryn_editor_caret_locate_source(
                  litryn_allocator_system(), fixture->view, fixture->source,
                  (litryn_source_id){SOURCE_ID}, litryn_source_revision(fixture->source),
                  litryn_source_length(fixture->source), post, &location, &reason, &target,
                  &location_measurement) == LITRYN_OK);
        CHECK(location == LITRYN_EDITOR_CARET_LOCATION_FOUND &&
              reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NONE &&
              target.kind == expected_target.kind && target.index == expected_target.index &&
              target.display_byte_offset == expected_target.display_byte_offset);
    }
    if (out_post != NULL)
    {
        *out_post = post;
    }
    if (out_update_reason != NULL)
    {
        *out_update_reason = update_measurement.reason;
    }
    if (out_location_measurement != NULL)
    {
        *out_location_measurement = location_measurement;
    }
    return true;
}

static bool block_text_equals(const action_fixture *fixture, size_t block_index,
                              const char *expected)
{
    litryn_editor_view_block block;
    unsigned char bytes[256];
    CHECK(litryn_editor_view_block_at(fixture->view, block_index, &block) == LITRYN_OK);
    size_t at = 0;
    for (size_t i = 0; i < block.run_count; ++i)
    {
        const size_t run_index = block.first_run + i;
        size_t length = 0;
        CHECK(litryn_editor_view_copy_run_text(
                  fixture->view, run_index, fixture->source, (litryn_source_id){SOURCE_ID},
                  litryn_source_revision(fixture->source), litryn_source_length(fixture->source),
                  NULL, 0, &length, NULL) == LITRYN_OK);
        CHECK(at + length < sizeof(bytes));
        CHECK(litryn_editor_view_copy_run_text(
                  fixture->view, run_index, fixture->source, (litryn_source_id){SOURCE_ID},
                  litryn_source_revision(fixture->source), litryn_source_length(fixture->source),
                  bytes + at, sizeof(bytes) - at, &length, NULL) == LITRYN_OK);
        at += length;
        if (i + 1 == block.run_count)
        {
            bytes[at] = 0;
            CHECK(strcmp((const char *)bytes, expected) == 0);
        }
    }
    CHECK(block.run_count != 0 || expected[0] == '\0');
    return true;
}

static bool literal_case(const char *before, litryn_editor_visual_target target,
                         const char *inserted, const char *after, expected_edit edit,
                         size_t input_source, size_t post_source,
                         litryn_editor_visual_target relocated)
{
    action_fixture fixture;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    CHECK(fixture_build(&fixture, before, strlen(before)));
    litryn_editor_action_request request =
        insert_request(&fixture, target, inserted, strlen(inserted));
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    CHECK(resolution.source_caret.position == input_source &&
          resolution.source_caret.revision == 1 && measurement.block_records_queried == 1 &&
          measurement.run_records_queried == (target.kind == LITRYN_EDITOR_VISUAL_RUN ? 1u : 0u));
    CHECK(expect_edits(plan, &edit, 1));
    litryn_authored_edit_caret post;
    CHECK(apply_roundtrip(&fixture, plan, after, strlen(after), relocated, &post, NULL, NULL));
    CHECK(post.position == post_source && post.revision == 2);
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);
    return true;
}

static bool literal_insertions(void)
{
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0}, "X",
                       "Xabc\n", (expected_edit){0, 0, "X", 1}, 0, 1,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}));
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X",
                       "aXbc\n", (expected_edit){1, 0, "X", 1}, 1, 2,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}));
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 3}, "X",
                       "abcX\n", (expected_edit){3, 0, "X", 1}, 3, 4,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 4}));
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "{",
                       "a\\{bc\n", (expected_edit){1, 0, "\\{", 2}, 1, 3,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1}));
    /* A paste or a committed composition is one such insertion: its braces are escaped too, so
     * no visual input writes a bare group. */
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                       "{x}", "a\\{x\\}bc\n", (expected_edit){1, 0, "\\{x\\}", 5}, 1, 6,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 3, 1}));
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "*",
                       "a*bc\n", (expected_edit){1, 0, "*", 1}, 1, 2,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}));
    CHECK(literal_case("abc\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                       "\xc3\xa9",
                       "a\xc3\xa9"
                       "bc\n",
                       (expected_edit){1, 0, "\xc3\xa9", 2}, 1, 3,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 3}));
    CHECK(literal_case("a\\*b\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                       "X", "aX\\*b\n", (expected_edit){1, 0, "X", 1}, 1, 2,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}));
    CHECK(literal_case("a\\*b\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1},
                       "X", "a\\*Xb\n", (expected_edit){3, 0, "X", 1}, 3, 4,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 2, 1}));
    CHECK(literal_case("\\strong{ab}\n",
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X",
                       "\\strong{aXb}\n", (expected_edit){9, 0, "X", 1}, 9, 10,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}));
    /* A prose script's text is typed into as \\strong's is (LANGUAGE_12 §12). */
    CHECK(literal_case("m^{23}\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1},
                       "X", "m^{2X3}\n", (expected_edit){4, 0, "X", 1}, 4, 5,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 2}));
    CHECK(literal_case("H_{2}O\n", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1},
                       "4", "H_{24}O\n", (expected_edit){4, 0, "4", 1}, 4, 5,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 2}));
    CHECK(literal_case("\\document\n\nabc\n ",
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X",
                       "\\document\n\naXbc\n ", (expected_edit){12, 0, "X", 1}, 12, 13,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}));
    CHECK(literal_case("\xef\xbb\xbf"
                       "abc\n",
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X",
                       "\xef\xbb\xbf"
                       "aXbc\n",
                       (expected_edit){4, 0, "X", 1}, 4, 5,
                       (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}));
    return true;
}

static bool unrelated_arbitrary_bytes(void)
{
    const unsigned char before[] = {'a', 'b', 'c', '\n', '\n', 0, 0xffu};
    const unsigned char after[] = {'a', 'X', 'b', 'c', '\n', '\n', 0, 0xffu};
    action_fixture fixture;
    CHECK(fixture_build(&fixture, before, sizeof(before)));
    const litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X", 1);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    const expected_edit edit = {1, 0, "X", 1};
    CHECK(expect_edits(plan, &edit, 1));
    CHECK(apply_roundtrip(&fixture, plan, after, sizeof(after),
                          (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}, NULL, NULL,
                          NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);
    return true;
}

typedef struct break_case
{
    const char *before;
    litryn_editor_visual_target target;
    litryn_authored_edit_line_ending ending;
    const char *after;
    expected_edit edit;
    size_t input_source;
    size_t post_source;
    litryn_editor_visual_target relocated;
    size_t blocks;
} break_case;

static bool paragraph_breaks(void)
{
    const break_case cases[] = {
        {"Hello",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 0},
         LITRYN_AUTHORED_EDIT_LINE_LF,
         "\\blankline{}\n\nHello",
         {0, 0, "\\blankline{}\n\n", 14},
         0,
         14,
         {LITRYN_EDITOR_VISUAL_RUN, 0, 0},
         2},
        {"Hello",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 2},
         LITRYN_AUTHORED_EDIT_LINE_LF,
         "He\n\nllo",
         {2, 0, "\n\n", 2},
         2,
         4,
         {LITRYN_EDITOR_VISUAL_RUN, 1, 0},
         2},
        {"Hello",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 5},
         LITRYN_AUTHORED_EDIT_LINE_LF,
         "Hello\n\n",
         {5, 0, "\n\n", 2},
         5,
         7,
         {LITRYN_EDITOR_VISUAL_PARAGRAPH_START, 7, 0},
         1},
        {"Hello",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 2},
         LITRYN_AUTHORED_EDIT_LINE_CRLF,
         "He\r\n\r\nllo",
         {2, 0, "\r\n\r\n", 4},
         2,
         6,
         {LITRYN_EDITOR_VISUAL_RUN, 1, 0},
         2},
        {"Hello",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 2},
         LITRYN_AUTHORED_EDIT_LINE_CR,
         "He\r\rllo",
         {2, 0, "\r\r", 2},
         2,
         4,
         {LITRYN_EDITOR_VISUAL_RUN, 1, 0},
         2},
        {"\\document\n\nHello\n ",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 2},
         LITRYN_AUTHORED_EDIT_LINE_LF,
         "\\document\n\nHe\n\nllo\n ",
         {13, 0, "\n\n", 2},
         13,
         15,
         {LITRYN_EDITOR_VISUAL_RUN, 1, 0},
         2},
        {"   test",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 0},
         LITRYN_AUTHORED_EDIT_LINE_LF,
         "\\blankline{}\n\n   test",
         {0, 0, "\\blankline{}\n\n", 14},
         3,
         17,
         {LITRYN_EDITOR_VISUAL_RUN, 0, 0},
         2},
        {"test   ",
         {LITRYN_EDITOR_VISUAL_RUN, 0, 4},
         LITRYN_AUTHORED_EDIT_LINE_LF,
         "test   \n\n",
         {7, 0, "\n\n", 2},
         4,
         9,
         {LITRYN_EDITOR_VISUAL_PARAGRAPH_START, 9, 0},
         1},
    };
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture fixture;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement measurement;
        CHECK(fixture_build(&fixture, cases[i].before, strlen(cases[i].before)));
        const litryn_editor_action_request request =
            break_request(&fixture, cases[i].target, cases[i].ending);
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
        CHECK(resolution.source_caret.position == cases[i].input_source);
        CHECK(expect_edits(plan, &cases[i].edit, 1));
        litryn_authored_edit_caret post;
        litryn_authored_update_reason update_reason;
        CHECK(apply_roundtrip(&fixture, plan, cases[i].after, strlen(cases[i].after),
                              cases[i].relocated, &post, &update_reason, NULL));
        if (i == 1)
        {
            CHECK(update_reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        }
        if (post.position != cases[i].post_source || post.revision != 2 ||
            litryn_editor_view_block_count(fixture.view) != cases[i].blocks)
        {
            fprintf(stderr, "break case %zu post=%zu revision=%" PRIu64 " blocks=%zu\n", i,
                    post.position, post.revision, litryn_editor_view_block_count(fixture.view));
        }
        CHECK(post.position == cases[i].post_source && post.revision == 2 &&
              litryn_editor_view_block_count(fixture.view) == cases[i].blocks);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool unsupported_actions(void)
{
    action_fixture fixture;
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
    litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_editor_action_resolution resolution = {0};

    const char *unsupported_owners[] = {
        "\\heading(level: 2){Title}",
        "\\unknown{Text}",
        "\\strong{before \\paragraph{kept} after}",
        "\\strong(bad: 1){body}",
        "Hello \\strong{Litryn — café λ 😀 *.\n\n\\paragraph{}\ntest",
        "Hello \\strong(a: 1\nb: 2){world}",
        "Hello \\format{before \\strong after} tail",
        "\\paragraph{Hello \\emph{broken",
    };
    for (size_t i = 0; i < COUNT(unsupported_owners); ++i)
    {
        CHECK(fixture_build(&fixture, unsupported_owners[i], strlen(unsupported_owners[i])));
        CHECK(litryn_editor_view_block_count(fixture.view) == 1);
        litryn_editor_action_request unsupported = insert_request(
            &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0}, "X",
            1);
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &unsupported, &plan,
                                               &disposition, &capability, &edit_capability,
                                               &resolution, NULL) == LITRYN_OK);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
              !resolution.has_source_caret && litryn_source_revision(fixture.source) == 1);
        if (i >= 4 && i != 7)
        {
            CHECK(litryn_editor_view_recovery_count(fixture.view) != 0);
            const litryn_editor_action_kind kinds[] = {LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK,
                                                       LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
                                                       LITRYN_EDITOR_ACTION_DELETE_FORWARD};
            for (size_t k = 0; k < COUNT(kinds); ++k)
            {
                unsupported.kind = kinds[k];
                CHECK(litryn_editor_action_plan_create(
                          litryn_allocator_system(), &unsupported, &plan, &disposition, &capability,
                          &edit_capability, &resolution, NULL) == LITRYN_OK);
                CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                      capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
                      !resolution.has_source_caret);
                CHECK(
                    litryn_source_revision(fixture.source) == 1 &&
                    source_equals(&fixture, unsupported_owners[i], strlen(unsupported_owners[i])));
            }
        }
        fixture_destroy(&fixture);
    }

    CHECK(fixture_build(&fixture, "\\paragraph(style: true){}", 25));
    litryn_editor_action_request request = break_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0},
        LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability != LITRYN_EDITOR_ACTION_CAPABLE);
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, "\\paragraph{x}", 13));
    request = break_request(&fixture,
                            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0},
                            LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan == NULL && capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK);
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, "\\paragraph{\\format{}}", 21));
    request = break_request(&fixture,
                            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0},
                            LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
          edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET &&
          !resolution.has_source_caret);
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, "\\format{hello}\n", 15));
    request = insert_request(&fixture,
                             (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}, "X", 1);
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan != NULL && resolution.has_source_caret);
    CHECK(apply_roundtrip(&fixture, plan, "\\format{heXllo}\n", 16,
                          (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 3}, NULL, NULL,
                          NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    plan = NULL;
    fixture_destroy(&fixture);

    const unsigned char invalid[] = {'a', 0xffu, 'b', '\n'};
    CHECK(fixture_build(&fixture, invalid, sizeof(invalid)));
    request = insert_request(&fixture,
                             (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0}, "X", 1);
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan == NULL && capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET);
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, "caf\xc3\xa9\n", 6));
    request = insert_request(&fixture,
                             (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 4}, "X", 1);
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan == NULL && capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_NO_EXACT_CARET);
    fixture_destroy(&fixture);

    return true;
}

static bool stale_and_lifetime(void)
{
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "abc\n", 4));
    litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X", 1);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);

    action_fixture wrong_source;
    CHECK(fixture_build(&wrong_source, "abc\n", 4));
    bool wrong_changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, wrong_source.source, &wrong_changed) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          wrong_changed && litryn_source_revision(wrong_source.source) == 1);
    CHECK(source_equals(&wrong_source, "abc\n", 4));
    fixture_destroy(&wrong_source);

    litryn_editor_view_destroy(fixture.view);
    fixture.view = NULL;
    litryn_authored_sidecar_destroy(fixture.sidecar);
    fixture.sidecar = NULL;
    litryn_authored_result_destroy(fixture.authored);
    fixture.authored = NULL;
    litryn_syntax_tree_destroy(fixture.syntax);
    fixture.syntax = NULL;
    litryn_token_stream_destroy(fixture.tokens);
    fixture.tokens = NULL;
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, fixture.source, &changed) == LITRYN_OK &&
          changed && litryn_source_revision(fixture.source) == 2);
    CHECK(source_equals(&fixture, "aXbc\n", 5));
    changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, fixture.source, &changed) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          !changed && litryn_source_revision(fixture.source) == 2);
    CHECK(source_equals(&fixture, "aXbc\n", 5));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);

    action_fixture left;
    CHECK(fixture_build(&left, "abc\n", 4));
    const litryn_editor_action_request valid = insert_request(
        &left, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X", 1);
    for (size_t variant = 0; variant < 4; ++variant)
    {
        action_fixture other;
        CHECK(fixture_build(&other, "abcd\n", 5));
        request = valid;
        if (variant == 0)
        {
            request.source = other.source;
        }
        else if (variant == 1)
        {
            request.syntax = other.syntax;
        }
        else if (variant == 2)
        {
            request.result = other.authored;
        }
        else
        {
            request.view = other.view;
        }
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
        litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
        litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        resolution = (litryn_editor_action_resolution){
            true, {{999}, 999, 999, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}, 999};
        measurement = (litryn_editor_action_measurement){.block_records_queried = 999};
        CHECK(litryn_editor_action_plan_create(
                  litryn_allocator_system(), &request, &plan, &disposition, &capability,
                  &edit_capability, &resolution, &measurement) == LITRYN_ERROR_INVALID_ARGUMENT &&
              plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              capability == LITRYN_EDITOR_ACTION_CAPABLE &&
              edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE && resolution.has_source_caret &&
              resolution.source_caret.source_id.value == 999 &&
              resolution.source_caret.revision == 999 && resolution.source_caret.position == 999 &&
              resolution.source_caret.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
              resolution.block == 999 && measurement.block_records_queried == 999);
        fixture_destroy(&other);
    }

    request = valid;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    bool applied = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, left.source, &applied) == LITRYN_OK &&
          applied);
    litryn_authored_text_edit_plan *sentinel = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
    litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &sentinel,
                                           &disposition, &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_ERROR_REVISION_MISMATCH &&
          sentinel == (litryn_authored_text_edit_plan *)(uintptr_t)1);
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&left);

    CHECK(fixture_build_flat(&left, "abc\n", 4));
    request = insert_request(&left, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                             "X", 1);
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&left);

    CHECK(fixture_build(&left, "abc", 3));
    left.source->revision = UINT64_MAX;
    litryn_editor_view_destroy(left.view);
    left.view = NULL;
    litryn_authored_sidecar_destroy(left.sidecar);
    left.sidecar = NULL;
    litryn_authored_result_destroy(left.authored);
    left.authored = NULL;
    CHECK(litryn_token_stream_lex(left.tokens, left.source, UINT64_MAX) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(left.syntax, left.source, left.tokens, UINT64_MAX) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), left.source, left.syntax,
                                            (litryn_source_id){SOURCE_ID}, &left.authored,
                                            &left.sidecar, NULL) == LITRYN_OK);
    CHECK(fixture_make_view(&left));
    request = insert_request(&left, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                             "X", 1);
    plan = NULL;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_ERROR_LIMIT &&
          plan == NULL && litryn_source_revision(left.source) == UINT64_MAX);
    fixture_destroy(&left);
    return true;
}

static bool operational_request_failures(void)
{
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "abc\n", 4));
    litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X", 1);
    const litryn_editor_action_request valid = request;
    for (size_t variant = 0; variant < 5; ++variant)
    {
        request = valid;
        litryn_result expected = LITRYN_ERROR_INVALID_ARGUMENT;
        if (variant == 0)
        {
            request.source_id.value += 1;
        }
        else if (variant == 1)
        {
            request.kind = (litryn_editor_action_kind)99;
        }
        else if (variant == 2)
        {
            request.target.kind = LITRYN_EDITOR_VISUAL_EMPTY_BLOCK;
            request.target.display_byte_offset = 1;
        }
        else if (variant == 3)
        {
            request.target.index = 999;
        }
        else
        {
            request = break_request(&fixture,
                                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                                    (litryn_authored_edit_line_ending)99);
        }
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
        litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        litryn_editor_action_resolution resolution = {
            true, {{999}, 999, 999, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}, 999};
        litryn_editor_action_measurement measurement = {.block_records_queried = 999};
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                               &disposition, &capability, &edit_capability,
                                               &resolution, &measurement) == expected);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_EDITOR_ACTION_CAPABLE &&
              edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE && resolution.block == 999 &&
              measurement.block_records_queried == 999);
    }
    fixture_destroy(&fixture);
    return true;
}

static bool source_noop_and_reverse_failures(void)
{
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "abc\n", 4));
    const litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL, 0);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK;
    litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement action_measurement;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           &action_measurement) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_EDITOR_ACTION_CAPABLE &&
          edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
          litryn_authored_text_edit_plan_edit_count(plan) == 0);
    litryn_authored_edit_caret post;
    CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK);
    CHECK(post.revision == 1 && post.position == 1 &&
          post.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, fixture.source, &changed) == LITRYN_OK &&
          !changed && litryn_source_revision(fixture.source) == 1);
    litryn_editor_caret_location_disposition location;
    litryn_editor_caret_location_reason reason;
    litryn_editor_visual_target target = {0};
    litryn_editor_caret_location_measurement location_measurement;
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), fixture.view, fixture.source,
                                            (litryn_source_id){SOURCE_ID}, 1, 4, post, &location,
                                            &reason, &target, &location_measurement) == LITRYN_OK);
    CHECK(location == LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND &&
          reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP);

    test_allocator_state baseline = {0};
    CHECK(litryn_editor_caret_locate_source(test_allocator_make(&baseline), fixture.view,
                                            fixture.source, (litryn_source_id){SOURCE_ID}, 1, 4,
                                            post, &location, &reason, &target,
                                            &location_measurement) == LITRYN_OK);
    CHECK(baseline.attempts == 0 && baseline.live_count == 0);
    test_allocator_state failing = {.fail_on_attempt = 1};
    target = (litryn_editor_visual_target){.kind = LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, .index = 99};
    CHECK(litryn_editor_caret_locate_source(test_allocator_make(&failing), fixture.view,
                                            fixture.source, (litryn_source_id){SOURCE_ID}, 1, 4,
                                            post, &location, &reason, &target,
                                            &location_measurement) == LITRYN_OK);
    CHECK(failing.attempts == 0 && location == LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND &&
          reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP && target.index == 99 &&
          location_measurement.caret_maps_built == 0 && location_measurement.query.queries == 1);
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, "a\\*b\n", 5));
    const litryn_authored_edit_caret inside_escape = {
        {SOURCE_ID}, 1, 2, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    target = (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 99, 99};
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), fixture.view, fixture.source,
                                            (litryn_source_id){SOURCE_ID}, 1, 5, inside_escape,
                                            &location, &reason, &target, NULL) == LITRYN_OK);
    CHECK(location == LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND &&
          reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP && target.index == 99);
    fixture_destroy(&fixture);
    return true;
}

static bool action_step(action_fixture *fixture, litryn_editor_action_request request,
                        const char *expected, litryn_editor_visual_target expected_target,
                        litryn_editor_visual_target *out_target)
{
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    CHECK(apply_roundtrip(fixture, plan, expected, strlen(expected), expected_target, NULL, NULL,
                          NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    *out_target = expected_target;
    return true;
}

static bool visual_action_histories(void)
{
    action_fixture fixture;
    litryn_editor_visual_target target = {LITRYN_EDITOR_VISUAL_RUN, 0, 1};
    CHECK(fixture_build(&fixture, "abcd", 4));
    CHECK(action_step(&fixture, insert_request(&fixture, target, "X", 1), "aXbcd",
                      (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2}, &target));
    CHECK(action_step(&fixture, insert_request(&fixture, target, "Y", 1), "aXYbcd",
                      (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 3}, &target));
    CHECK(action_step(&fixture, break_request(&fixture, target, LITRYN_AUTHORED_EDIT_LINE_LF),
                      "aXY\n\nbcd", (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 0},
                      &target));
    CHECK(action_step(&fixture, insert_request(&fixture, target, "Z", 1), "aXY\n\nZbcd",
                      (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 1}, &target));
    CHECK(action_step(&fixture, insert_request(&fixture, target, "*", 1), "aXY\n\nZ*bcd",
                      (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 2}, &target));
    CHECK(litryn_editor_view_block_count(fixture.view) == 2 &&
          block_text_equals(&fixture, 0, "aXY") && block_text_equals(&fixture, 1, "Z*bcd"));
    fixture_destroy(&fixture);

    return true;
}

static bool sweep_action_allocations(litryn_editor_action_request request)
{
    test_allocator_state baseline = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    CHECK(create_plan(test_allocator_make(&baseline), &request, &plan, &resolution, &measurement));
    const size_t attempts = baseline.attempts;
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(attempts >= 4 && baseline.live_count == 0 &&
          baseline.allocations == baseline.deallocations && !baseline.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
        litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        litryn_editor_action_resolution sentinel = {
            true, {{999}, 999, 999, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}, 999};
        CHECK(litryn_editor_action_plan_create(test_allocator_make(&state), &request, &plan,
                                               &disposition, &capability, &edit_capability,
                                               &sentinel, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 && sentinel.block == 999 &&
              state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
    }
    plan = NULL;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    litryn_authored_text_edit_plan_destroy(plan);
    return true;
}

static bool allocation_failures(void)
{
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "abc\n", 4));
    litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "*", 1);
    CHECK(sweep_action_allocations(request));
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, "abc", 3));
    request = break_request(&fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                            LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(sweep_action_allocations(request));
    fixture_destroy(&fixture);

    return true;
}

static bool action_scale_case(size_t count, size_t *out_context, size_t *out_reverse_probes)
{
    CHECK(count <= SIZE_MAX / 3);
    const size_t length = count * 3;
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        memcpy(source + i * 3, "x\n\n", 3);
    }
    action_fixture fixture;
    CHECK(fixture_build(&fixture, source, length));
    const size_t run = count / 2;
    const litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, run, 1}, "Y", 1);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
    CHECK(measurement.block_records_queried == 1 && measurement.run_records_queried == 1 &&
          measurement.caret_query.literal_bytes_inspected == 1 &&
          measurement.caret_query.candidates_produced == 1 && measurement.caret_maps_built == 0);
    *out_context = measurement.authored_edit.context_bytes_inspected;

    litryn_editor_caret_location_disposition disposition;
    litryn_editor_caret_location_reason reason;
    litryn_editor_visual_target target = {0};
    litryn_editor_caret_location_measurement location;
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), fixture.view, fixture.source,
                                            (litryn_source_id){SOURCE_ID}, 1, length,
                                            resolution.source_caret, &disposition, &reason, &target,
                                            &location) == LITRYN_OK);
    CHECK(disposition == LITRYN_EDITOR_CARET_LOCATION_FOUND && target.index == run &&
          target.display_byte_offset == 1 && location.caret_maps_built == 0 &&
          location.query.queries == 1 && location.query.literal_bytes_inspected == 1);
    *out_reverse_probes = location.block_records_probed + location.run_records_probed;
    printf("visual action blocks=%zu plan_context=%zu query_bytes=%zu reverse_probes=%zu\n", count,
           *out_context, measurement.caret_query.literal_bytes_inspected, *out_reverse_probes);
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, length, 1);
    return true;
}

static bool scaling(void)
{
    const size_t counts[] = {1000, 8000, 32000};
    size_t fixed_context = 0;
    for (size_t i = 0; i < COUNT(counts); ++i)
    {
        size_t context = 0;
        size_t probes = 0;
        CHECK(action_scale_case(counts[i], &context, &probes));
        if (i == 0)
        {
            fixed_context = context;
        }
        CHECK(context == fixed_context && probes < 64);
    }

    const size_t lengths[] = {32, 4096, 128 * 1024};
    for (size_t i = 0; i < COUNT(lengths); ++i)
    {
        char *source = NULL;
        CHECK(lengths[i] < SIZE_MAX && litryn_allocate(litryn_allocator_system(), lengths[i] + 1, 1,
                                                       (void **)&source) == LITRYN_OK);
        memset(source, 'a', lengths[i]);
        source[lengths[i]] = '\n';
        action_fixture fixture;
        CHECK(fixture_build(&fixture, source, lengths[i] + 1));
        const litryn_editor_action_request request = insert_request(
            &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, lengths[i] / 2},
            "X", 1);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement measurement;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
        CHECK(measurement.block_records_queried == 1 && measurement.run_records_queried == 1 &&
              measurement.caret_query.literal_bytes_inspected == lengths[i] &&
              measurement.caret_query.candidates_produced == 1 &&
              measurement.caret_query.allocation_calls == 0 && measurement.caret_maps_built == 0);
        printf("visual action run_bytes=%zu query_bytes=%zu candidates=%zu query_allocated=%zu "
               "plan_context=%zu\n",
               lengths[i], measurement.caret_query.literal_bytes_inspected,
               measurement.caret_query.candidates_produced, measurement.caret_query.allocated_bytes,
               measurement.authored_edit.context_bytes_inspected);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&fixture);
        litryn_deallocate(litryn_allocator_system(), source, lengths[i] + 1, 1);
    }
    return true;
}

static bool negative_control(void)
{
    action_fixture fixture;
    if (!fixture_build(&fixture, "abc\n", 4))
    {
        return false;
    }
    const litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, "X", 1);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement measurement;
    if (!create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement))
    {
        fixture_destroy(&fixture);
        return false;
    }
    const bool wrong_source_matched = resolution.source_caret.position == 2;
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);
    return wrong_source_matched;
}

static bool deletion_commands(void)
{
    static const struct
    {
        const char *before, *after;
        size_t start, end;
    } cases[] = {
        {"abc", "ac", 1, 2},
        {"æxø", "æø", 2, 3},
        {"La\xcc\x8aR", "LR", 1, 4},
        {"LåR", "LR", 1, 3},
        {"Lक्षR", "LR", 1, 10},
        {"L👩‍🚀R", "LR", 1, 12},
        {"L\\!\xcc\x81R", "LR", 1, 5},
        {"L\r\n\xcc\x81R", "LR", 1, 5},

        {"a\xcc\x8a= title", "= title", 0, 3},
        {"\\document\nabc ", "\\document\nac ", 11, 12},
        {"L\n\xcc\x81R", "LR", 1, 4},
        {"L\r\xcc\x81R", "LR", 1, 4},
        {"a\\space{}b", "ab", 1, 9},
        {"a      b", "ab", 1, 7},
        {"a\t \tb", "ab", 1, 4},
        {"a\\space{}\xcc\x81"
         "b",
         "ab", 1, 11},
        /* In a prose script, a character of its text; its braces stay. */
        {"m^{23}x", "m^{2}x", 4, 5},
        {"H_{24}O", "H_{2}O", 4, 5},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        for (size_t shell = 0; shell < ((c != 9) ? 2u : 1u); ++shell)
        {
            char before[256];
            char after[256];
            CHECK(snprintf(before, sizeof(before), "%s%s%s", shell ? "\\document\n" : "",
                           cases[c].before, shell ? "" : "") > 0);
            CHECK(snprintf(after, sizeof(after), "%s%s%s", shell ? "\\document\n" : "",
                           cases[c].after, shell ? "" : "") > 0);
            const size_t base = shell ? 10u : 0u;
            for (size_t direction = 0; direction < 2; ++direction)
            {
                action_fixture fixture;
                CHECK(fixture_build(&fixture, before, strlen(before)));
                const size_t position = base + (direction == 0 ? cases[c].end : cases[c].start);
                litryn_editor_visual_target target = {0};
                litryn_editor_caret_location_disposition located;
                litryn_editor_caret_location_reason reason;
                const litryn_authored_edit_caret caret = {
                    {SOURCE_ID},
                    1,
                    position,
                    position == base ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                     : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                CHECK(litryn_editor_caret_locate_source(
                          litryn_allocator_system(), fixture.view, fixture.source,
                          (litryn_source_id){SOURCE_ID}, 1, strlen(before), caret, &located,
                          &reason, &target, NULL) == LITRYN_OK);
                CHECK(located == LITRYN_EDITOR_CARET_LOCATION_FOUND);
                litryn_editor_action_request request = insert_request(&fixture, target, NULL, 0);
                request.kind = direction == 0 ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                              : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_editor_action_resolution resolution;
                litryn_editor_action_measurement measurement;

                CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution,
                                  &measurement));
                CHECK(measurement.deletion.allocation_calls == 0 &&
                      measurement.deletion.text_buffer_bytes_copied == 0);
                litryn_authored_edit_caret post;
                CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK);
                const bool empty = false;
                const bool scripted = c >= 16; /* The prose script rows, the last two. */
                const size_t expected_position = base + (c == 8 ? 0 : cases[c].start);
                CHECK(post.position == expected_position);
                if (shell && c != 8)
                {
                    const expected_edit edit = {base + cases[c].start,
                                                cases[c].end - cases[c].start, NULL, 0};
                    CHECK(expect_edits(plan, &edit, 1));
                    CHECK(sweep_action_allocations(request));
                }
                CHECK(post.affinity == (empty || cases[c].start == 0
                                            ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                            : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
                CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);
                CHECK(apply_roundtrip(
                    &fixture, plan, after, strlen(after),
                    (litryn_editor_visual_target){
                        empty ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK : LITRYN_EDITOR_VISUAL_RUN,
                        scripted ? 1u : 0u,
                        empty || c == 8 ? 0
                        : c == 9        ? 1
                        : scripted      ? 1 /* After the 2, in the script's run. */
                                        : cases[c].start},
                    NULL, NULL, NULL));
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&fixture);
            }
        }
    }
    return true;
}

static bool deletion_rejections_and_edges(void)
{
    static const struct
    {
        const char *source;
        size_t run, offset;
        bool backward;
        litryn_editor_action_capability capability;
    } cases[] = {
        {"La\xcc\x8aR", 0, 2, false, LITRYN_EDITOR_ACTION_UNSUPPORTED_GRAPHEME_BOUNDARY},
        {"🇦 🇧", 0, 5, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM},
        {"🇦 🇧", 0, 4, false, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM},
        {"a\nb", 0, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_REPRESENTATION},
        {"a \nb", 0, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_REPRESENTATION},
        {"a\n b", 2, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_REPRESENTATION},
        {"a\nb\nc", 2, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_REPRESENTATION},
        {"ab\xff", 0, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET},
        {"a\\!b\xff", 0, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET},

        {"\\document\n\n-- barrier\n\nabc ", 0, 0, true,
         LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_EDGE},

        {"🇦\\space{}🇧", 1, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM},
        {"🇦  🇧", 1, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM},
        {"a  \xcc\x81"
         "b",
         1, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_GRAPHEME_BOUNDARY},
        {"a\\space{}\xcc\x81"
         "b",
         1, 1, true, LITRYN_EDITOR_ACTION_UNSUPPORTED_GRAPHEME_BOUNDARY},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t shell = 0; shell < (i < 9 ? 2u : 1u); ++shell)
        {
            char source[256];
            CHECK(snprintf(source, sizeof(source), "%s%s%s", shell ? "\\document\n" : "",
                           cases[i].source, shell ? "" : "") > 0);
            action_fixture fixture;
            CHECK(fixture_build(&fixture, source, strlen(source)));
            litryn_editor_action_request request =
                insert_request(&fixture,
                               (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[i].run,
                                                             cases[i].offset},
                               NULL, 0);
            request.kind = cases[i].backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                             : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability edit_capability;
            litryn_editor_action_resolution resolution;
            const litryn_result status = litryn_editor_action_plan_create(
                litryn_allocator_system(), &request, &plan, &disposition, &capability,
                &edit_capability, &resolution, NULL);
            if (status != LITRYN_OK)
                fprintf(stderr, "rejection status case %zu source %s status %d\n", i, source,
                        status);
            CHECK(status == LITRYN_OK);
            if (capability != cases[i].capability)
            {
                fprintf(stderr, "reject %zu actual %d expected %d\n", i, (int)capability,
                        (int)cases[i].capability);
            }
            CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                  capability == cases[i].capability);
            CHECK(litryn_source_revision(fixture.source) == 1 &&
                  source_equals(&fixture, source, strlen(source)));
            CHECK(request.target.kind == LITRYN_EDITOR_VISUAL_RUN &&
                  request.target.index == cases[i].run &&
                  request.target.display_byte_offset == cases[i].offset);
            fixture_destroy(&fixture);
        }
    }
    const char *edges[] = {"abc", "\\document\nabc ", "-- pre\n\\document  \r\nabc\r\n \n-- post"};
    for (size_t i = 0; i < COUNT(edges); ++i)
    {
        for (size_t direction = 0; direction < 2; ++direction)
        {
            action_fixture fixture;
            CHECK(fixture_build(&fixture, edges[i], strlen(edges[i])));
            const litryn_editor_visual_target target = {LITRYN_EDITOR_VISUAL_RUN, 0,
                                                        direction == 1 ? 3 : 0};
            litryn_editor_action_request request = insert_request(&fixture, target, NULL, 0);
            request.kind = direction == 0 ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                          : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability edit_capability;
            litryn_editor_action_resolution resolution;
            test_allocator_state baseline = {0};
            CHECK(litryn_editor_action_plan_create(test_allocator_make(&baseline), &request, &plan,
                                                   &disposition, &capability, &edit_capability,
                                                   &resolution, NULL) == LITRYN_OK);
            if (i != 0 && (direction == 0 || i == 2))
            {
                CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
                CHECK(litryn_source_revision(fixture.source) == 1 &&
                      source_equals(&fixture, edges[i], strlen(edges[i])));
                CHECK(baseline.live_count == 0);
                fixture_destroy(&fixture);
                continue;
            }
            CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP);
            bool changed = true;
            CHECK(litryn_authored_text_edit_plan_apply(plan, fixture.source, &changed) ==
                      LITRYN_OK &&
                  !changed);
            litryn_authored_edit_caret post;
            CHECK(litryn_authored_text_edit_plan_caret(plan, &post) == LITRYN_OK);
            CHECK(post.position == resolution.source_caret.position &&
                  post.affinity == resolution.source_caret.affinity && post.revision == 1);
            CHECK(litryn_source_revision(fixture.source) == 1 &&
                  source_equals(&fixture, edges[i], strlen(edges[i])));
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(baseline.live_count == 0);
            for (size_t fail = 1; fail <= baseline.attempts; ++fail)
            {
                test_allocator_state failing = {.fail_on_attempt = fail};
                plan = NULL;
                CHECK(litryn_editor_action_plan_create(
                          test_allocator_make(&failing), &request, &plan, &disposition, &capability,
                          &edit_capability, &resolution, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(failing.live_count == 0 && plan == NULL);
            }
            fixture_destroy(&fixture);
        }
    }
    return true;
}

static bool deletion_streaming_and_failures(void)
{
    const char *units[] = {/* Unicode 18 GraphemeBreakTest lines 871, 875, 879. */
                           "ᬅ᭄ᬳᬃ",
                           "ᳵক",
                           "𑨺𑨋",
                           "æ",
                           "ø",
                           "å",
                           "Æ",
                           "Ø",
                           "Å",
                           "é",
                           "a\xcc\x8a",
                           "λ",
                           "Ж",
                           "نّ",
                           "שָ",
                           "क्ष",
                           "का",
                           "각",
                           "각",
                           "中",
                           "ก้",
                           "👍🏽",
                           "✈️",
                           "👩‍🚀",
                           "🇦🇧",
                           "\xcc\x81",
                           "\xe2\x80\x8d",
                           "\xee\x80\x80",
                           "\xcd\xb8",
                           "\xc2\xa0",
                           "\xe3\x80\x80"};
    for (size_t u = 0; u < COUNT(units); ++u)
    {
        for (size_t shell = 0; shell < (u == 10 || u == 23 || u == 24 ? 2u : 1u); ++shell)
        {
            /* Leading combining/joining scalars attach to L: retain a separated ordinary
             * suffix and select a start-of-Text cluster instead. */
            char before[128];
            char after[128];
            const size_t n = strlen(units[u]);
            const size_t base = shell ? 10u : 0u;
            CHECK(snprintf(before, sizeof(before), "%s%sZ%s", shell ? "\\document\n" : "", units[u],
                           shell ? "" : "") > 0);
            CHECK(snprintf(after, sizeof(after), "%sZ%s", shell ? "\\document\n" : "",
                           shell ? "" : "") > 0);
            for (size_t split = 1; split < n + 1; ++split)
            {
                action_fixture fixture;
                CHECK(fixture_build(&fixture, before, strlen(before)));
                litryn_editor_view_destroy(fixture.view);
                fixture.view = NULL;
                litryn_authored_sidecar_destroy(fixture.sidecar);
                fixture.sidecar = NULL;
                litryn_authored_result_destroy(fixture.authored);
                fixture.authored = NULL;
                const litryn_source_edit edit = {base + split, n + 1 - split, before + base + split,
                                                 n + 1 - split};
                /* Force physically distinct append storage with a temporary different byte. */
                const litryn_source_edit temporary = {base + split, 1, "!", 1};
                CHECK(litryn_source_apply(fixture.source, 1, &temporary, 1) == LITRYN_OK);
                CHECK(litryn_source_apply(fixture.source, litryn_source_revision(fixture.source),
                                          &edit, 1) == LITRYN_OK);
                const litryn_u64 revision = litryn_source_revision(fixture.source);
                CHECK(litryn_token_stream_lex(fixture.tokens, fixture.source, revision) ==
                      LITRYN_OK);
                CHECK(litryn_syntax_tree_parse(fixture.syntax, fixture.source, fixture.tokens,
                                               revision) == LITRYN_OK);
                CHECK(litryn_authored_update_initialize(
                          litryn_allocator_system(), fixture.source, fixture.syntax,
                          (litryn_source_id){SOURCE_ID}, &fixture.authored, &fixture.sidecar,
                          NULL) == LITRYN_OK);
                CHECK(fixture_make_view(&fixture));
                litryn_editor_view_run run;
                CHECK(litryn_editor_view_run_at(fixture.view, 0, &run) == LITRYN_OK);
                litryn_editor_delete_selection selected;
                litryn_editor_delete_measurement measurement;
                const litryn_authored_delete_domain domain = {.start = base, .end = base + n + 1};
                CHECK(litryn_editor_delete_select(fixture.source, revision, fixture.authored,
                                                  run.text, domain, base, false, &selected,
                                                  &measurement) == LITRYN_OK);
                CHECK(selected.outcome == LITRYN_EDITOR_DELETE_SELECTED && selected.start == base &&
                      selected.end == base + n);
                /* Both deletion directions select the same complete Unicode EGC. */
                litryn_editor_delete_selection backward;
                litryn_editor_delete_measurement backward_work;
                CHECK(litryn_editor_delete_select(fixture.source, revision, fixture.authored,
                                                  run.text, domain, base + n, true, &backward,
                                                  &backward_work) == LITRYN_OK);
                CHECK(backward.outcome == LITRYN_EDITOR_DELETE_SELECTED &&
                      backward.start == selected.start && backward.end == selected.end);
                CHECK(measurement.original.bytes_decoded == n + 1 &&
                      measurement.surviving.bytes_decoded == n + 1 &&
                      measurement.original.spans_visited >= 2);
                CHECK(measurement.allocation_calls == 0 &&
                      measurement.text_buffer_bytes_copied == 0);
                litryn_editor_action_request request = insert_request(
                    &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0}, NULL,
                    0);
                request.kind = LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_editor_action_resolution resolution;
                litryn_editor_action_measurement action;
                CHECK(
                    create_plan(litryn_allocator_system(), &request, &plan, &resolution, &action));
                CHECK(litryn_source_compact(fixture.source, revision) == LITRYN_OK);
                CHECK(apply_roundtrip(&fixture, plan, after, strlen(after),
                                      (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0},
                                      NULL, NULL, NULL));
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&fixture);
            }
        }
    }
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "La\xcc\x8aR", 5));
    litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 4}, NULL, 0);
    request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
    CHECK(sweep_action_allocations(request));
    fixture_destroy(&fixture);
    return true;
}

static bool deletion_long_cluster_and_bytes(void)
{
    const size_t marks = 65536;
    const size_t length = 2 * marks + 2;
    unsigned char *bytes = malloc(length);
    CHECK(bytes != NULL);
    bytes[0] = 'a';
    bytes[length - 1] = 'Z';
    for (size_t i = 0; i < marks; ++i)
    {
        bytes[1 + 2 * i] = 0xccu;
        bytes[2 + 2 * i] = 0x81u;
    }
    test_allocator_state allocation = {0};
    action_fixture fixture;
    CHECK(
        fixture_build_source_allocator(&fixture, bytes, length, test_allocator_make(&allocation)));
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_at(fixture.view, 0, &run) == LITRYN_OK);
    litryn_editor_delete_selection selected;
    litryn_editor_delete_measurement work;
    const size_t attempts = allocation.attempts;
    allocation.fail = true;
    CHECK(litryn_editor_delete_select(fixture.source, 1, fixture.authored, run.text,
                                      (litryn_authored_delete_domain){.start = 0, .end = length}, 0,
                                      false, &selected, &work) == LITRYN_OK);
    CHECK(selected.outcome == LITRYN_EDITOR_DELETE_SELECTED && selected.end == length - 1);
    CHECK(work.original.bytes_decoded == length && work.surviving.bytes_decoded == length &&
          allocation.attempts == attempts);
    litryn_editor_delete_selection sentinel = {.outcome = LITRYN_EDITOR_DELETE_EDGE, .start = 777};
    litryn_editor_delete_measurement sentinel_work = {.state_bytes = 777};
    CHECK(litryn_editor_delete_select(fixture.source, 2, fixture.authored, run.text,
                                      (litryn_authored_delete_domain){.start = 0, .end = length}, 0,
                                      false, &sentinel,
                                      &sentinel_work) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(sentinel.start == 777 && sentinel_work.state_bytes == 777);
    allocation.fail = false;
    fixture_destroy(&fixture);
    free(bytes);
    CHECK(allocation.live_count == 0 && !allocation.metadata_error);
    const unsigned char controls[] = {0, 1, 9, 0x7f};
    for (size_t i = 0; i < COUNT(controls); ++i)
    {
        const unsigned char source[] = {'a', controls[i], 'z'};
        CHECK(fixture_build(&fixture, source, 3));
        litryn_editor_action_request request = insert_request(
            &fixture,
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, controls[i] == 9 ? 1u : 0u,
                                          controls[i] == 9 ? 1u : 2u},
            NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement measurement;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &measurement));
        CHECK(apply_roundtrip(&fixture, plan, "az", 2,
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL,
                              NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool deletion_lifetime_and_edges(void)
{
    for (size_t direction = 0; direction < 2; ++direction)
    {
        action_fixture fixture;
        CHECK(fixture_build(&fixture, "a\\!b", 4));
        const litryn_editor_visual_target target = {
            LITRYN_EDITOR_VISUAL_RUN, direction == 0 ? 2u : 0u, direction == 0 ? 0u : 1u};
        litryn_editor_action_request request = insert_request(&fixture, target, NULL, 0);
        request.kind = direction == 0 ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                      : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(resolution.source_caret.affinity == (direction == 0
                                                       ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                       : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
        litryn_source *wrong = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), "a\\!b", 4, &wrong) == LITRYN_OK);
        bool changed = false;
        CHECK(litryn_authored_text_edit_plan_apply(plan, wrong, &changed) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !changed);
        litryn_source_destroy(wrong);
        litryn_source *source = fixture.source;
        fixture.source = NULL;
        fixture_destroy(&fixture);
        CHECK(litryn_source_compact(source, 1) == LITRYN_OK);
        CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK && changed);
        unsigned char bytes[2];
        CHECK(litryn_source_copy(source, 2, 0, 2, bytes) == LITRYN_OK &&
              memcmp(bytes, "ab", 2) == 0);
        CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) != LITRYN_OK);
        litryn_authored_text_edit_plan_destroy(plan);
        litryn_source_destroy(source);
    }
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "abc", 3));
    fixture.source->revision = UINT64_MAX;
    litryn_editor_view_destroy(fixture.view);
    fixture.view = NULL;
    litryn_authored_sidecar_destroy(fixture.sidecar);
    fixture.sidecar = NULL;
    litryn_authored_result_destroy(fixture.authored);
    fixture.authored = NULL;
    CHECK(litryn_token_stream_lex(fixture.tokens, fixture.source, UINT64_MAX) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture.syntax, fixture.source, fixture.tokens, UINT64_MAX) ==
          LITRYN_OK);
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), fixture.source,
                                            fixture.syntax, (litryn_source_id){SOURCE_ID},
                                            &fixture.authored, &fixture.sidecar,
                                            NULL) == LITRYN_OK);
    CHECK(fixture_make_view(&fixture));
    litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 0}, NULL, 0);
    request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_editor_action_capability capability;
    litryn_authored_edit_capability edit_capability;
    litryn_editor_action_resolution resolution;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(disposition == LITRYN_AUTHORED_EDIT_NOOP && plan != NULL);
    litryn_authored_text_edit_plan_destroy(plan);
    plan = NULL;
    request.target.display_byte_offset = 2;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_ERROR_LIMIT &&
          plan == NULL);
    CHECK(litryn_source_revision(fixture.source) == UINT64_MAX);
    fixture_destroy(&fixture);
    return true;
}

static bool deletion_negative_control(void)
{
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "🇦 🇧", 9));
    litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 5}, NULL, 0);
    request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_editor_action_capability capability;
    litryn_authored_edit_capability edit_capability;
    litryn_editor_action_resolution resolution;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    CHECK(plan == NULL && capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM);
    fixture_destroy(&fixture);
    /* Deliberately unsound seam policy must fail this named rejection assertion. */
    capability = LITRYN_EDITOR_ACTION_CAPABLE;
    CHECK(capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM);
    return true;
}

/* Hand-specified source/caret policy: delete the invocation, never its
 * surrounding whitespace. The ordinary and explicit predecessor remain exact. */

/* The optional full-pair executable changes only the linked deletion TU.
 * This flag changes expected work, never production command semantics. */
static bool deletion_boundary_work(bool full_pair)
{
    const size_t lengths[] = {5, 1048576};
    for (size_t k = 0; k < COUNT(lengths); ++k)
    {
        const size_t n = lengths[k];
        char *bytes = malloc(n);
        CHECK(bytes != NULL);
        memset(bytes, 'a', n);
        action_fixture f;
        CHECK(fixture_build(&f, bytes, n));
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK);
        const size_t positions[] = {0, 1, n / 2, n - 1, n};
        for (size_t i = 0; i < COUNT(positions); ++i)
        {
            for (size_t direction = 0; direction < 2; ++direction)
            {
                const size_t caret = positions[i];
                const bool backward = direction != 0;
                const bool edge = backward ? caret == 0 : caret == n;
                const size_t a = edge ? 0 : (backward ? caret - 1 : caret);
                const size_t b = a + 1;
                const size_t old_calls = full_pair || edge ? n - 1 : (b < n ? b : n - 1);
                const size_t survivor_calls = edge ? 0 : (full_pair ? n - 2 : (a && b < n ? a : 0));
                litryn_editor_delete_selection selected;
                litryn_editor_delete_pass_measurement old;
                litryn_editor_delete_pass_measurement survivor = {0};
                const litryn_authored_delete_domain domain = {.end = n};
                CHECK(litryn_editor_delete_discover(f.source, 1, f.authored, run.text, domain,
                                                    caret, backward, &selected, &old) == LITRYN_OK);
                CHECK(old.boundary_calls == old_calls && old.bytes_decoded == n);
                if (!edge)
                {
                    CHECK(selected.outcome == LITRYN_EDITOR_DELETE_SELECTED &&
                          selected.start == a && selected.end == b);
                    CHECK(litryn_editor_delete_survivors(f.source, 1, f.authored, run.text, domain,
                                                         selected, &selected,
                                                         &survivor) == LITRYN_OK);
                    CHECK(selected.outcome == LITRYN_EDITOR_DELETE_SELECTED &&
                          selected.retained_prefix == (a != 0));
                    CHECK(survivor.bytes_decoded == n);
                }
                else
                {
                    CHECK(selected.outcome == LITRYN_EDITOR_DELETE_EDGE);
                }
                CHECK(survivor.boundary_calls == survivor_calls);
                litryn_editor_action_request request = insert_request(
                    &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, caret}, NULL, 0);
                request.kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                        : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_editor_action_resolution resolution;
                litryn_editor_action_measurement work;
                litryn_authored_edit_disposition disposition;
                litryn_editor_action_capability capability;
                litryn_authored_edit_capability edit_capability;
                CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                       &disposition, &capability, &edit_capability,
                                                       &resolution, &work) == LITRYN_OK);
                CHECK(plan != NULL && capability == LITRYN_EDITOR_ACTION_CAPABLE);
                CHECK(disposition ==
                      (edge ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED));
                CHECK(work.deletion.original.boundary_calls == old_calls &&
                      work.deletion.surviving.boundary_calls == survivor_calls);
                CHECK(work.deletion.original.bytes_decoded +
                          work.deletion.surviving.bytes_decoded ==
                      (edge ? n : 2 * n));
                litryn_authored_text_edit_plan_destroy(plan);
            }
        }
        fixture_destroy(&f);
        free(bytes);
    }
    return true;
}

static bool visual_range_actions(void)
{
    static const char *const openings[] = {"\\strong{", "\\emph{", "\\strike{", "^{", "_{"};
    for (size_t body = 0; body < 2; ++body)
    {
        for (size_t kind = 0; kind < sizeof(openings) / sizeof(openings[0]); ++kind)
        {
            for (size_t off = 0; off < 2; ++off)
            {
                char bytes[160];
                const char *prefix = body ? "\\document\n\n" : "";
                const size_t opening = strlen(openings[kind]);
                snprintf(bytes, sizeof(bytes), "%sSome %simportant%s text.\n\nTail.%s", prefix,
                         off ? openings[kind] : "", off ? "}" : "", body ? "\n " : "");
                action_fixture f;
                CHECK(fixture_build(&f, bytes, strlen(bytes)));
                litryn_editor_range_action_request request = {
                    .source = f.source,
                    .syntax = f.syntax,
                    .result = f.authored,
                    .view = f.view,
                    .source_id = {SOURCE_ID},
                    .expected_revision = 1,
                    .expected_length = strlen(bytes),
                    .visual = {.start = {.kind = LITRYN_EDITOR_VISUAL_RUN,
                                         .index = off ? 1u : 0u,
                                         .display_byte_offset = off ? 0u : 5u},
                               .end = {.kind = LITRYN_EDITOR_VISUAL_RUN,
                                       .index = off ? 1u : 0u,
                                       .display_byte_offset = off ? 9u : 14u}},
                    .operation = LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER,
                    .as.wrapper.kind = (litryn_authored_wrapper_kind)kind,
                    .as.wrapper.state =
                        off ? LITRYN_AUTHORED_EDIT_WRAPPER_OFF : LITRYN_AUTHORED_EDIT_WRAPPER_ON};
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                const litryn_authored_wrapper_kind invalid[] = {(litryn_authored_wrapper_kind)-1,
                                                                (litryn_authored_wrapper_kind)5,
                                                                (litryn_authored_wrapper_kind)99};
                for (size_t bad = 0; bad < sizeof(invalid) / sizeof(invalid[0]); ++bad)
                {
                    request.as.wrapper.kind = invalid[bad];
                    disposition = LITRYN_AUTHORED_EDIT_NOOP;
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                    range = (litryn_editor_selection_range){.selection = {.start = 1234}};
                    work = (litryn_editor_range_action_measurement){0};
                    CHECK(litryn_editor_range_action_plan_create(
                              litryn_allocator_system(), &request, &plan, &disposition, &capability,
                              &range, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
                    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                          range.selection.start == 1234 &&
                          work.selection.endpoints[0].query.queries == 0 &&
                          litryn_source_revision(f.source) == 1);
                }
                request.as.wrapper.kind = (litryn_authored_wrapper_kind)kind;
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, &work) == LITRYN_OK);
                CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan != NULL);
                CHECK(range.selection.start == strlen(prefix) + 5 + (off ? opening : 0) &&
                      range.selection.length == 9 &&
                      range.selection.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      range.selection.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                CHECK(work.selection.endpoints[0].query.queries == 1 &&
                      work.selection.endpoints[1].query.queries == 1 &&
                      work.selection.endpoints[0].caret_maps_built == 0);
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 2);
                litryn_source_edit edits[2];
                CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edits[0]) == LITRYN_OK);
                CHECK(litryn_authored_text_edit_plan_edit(plan, 1, &edits[1]) == LITRYN_OK);
                CHECK(edits[0].start == strlen(prefix) + 5 &&
                      edits[0].delete_length == (off ? opening : 0) &&
                      edits[0].insert_length == (off ? 0 : opening));
                CHECK(edits[1].start == strlen(prefix) + 14 + (off ? opening : 0) &&
                      edits[1].delete_length == off && edits[1].insert_length == (off ? 0u : 1u));
                CHECK(off || memcmp(edits[0].insert, openings[kind], opening) == 0);
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
                CHECK(post.start == strlen(prefix) + 5 + (off ? 0 : opening) && post.length == 9 &&
                      post.revision == 2);
                /* The visual adapter preserves detached-plan ownership and compaction. */
                litryn_editor_view_destroy(f.view);
                f.view = NULL;
                litryn_authored_sidecar_destroy(f.sidecar);
                f.sidecar = NULL;
                litryn_authored_result_destroy(f.authored);
                f.authored = NULL;
                litryn_syntax_tree_destroy(f.syntax);
                f.syntax = NULL;
                CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
                bool changed = false;
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      changed);
                CHECK(litryn_source_revision(f.source) == 2);
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
                      LITRYN_ERROR_REVISION_MISMATCH);
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }
        }
    }

    static const struct
    {
        const char *bytes;
        size_t run, start, end;
        bool prepared;
    } cases[] = {
        {"Some café text.", 0, 5, 10, true},
        {"Some cafe\xcc\x81 text.", 0, 5, 11, true},
        {"Some café text.", 0, 5, 9, false},
        {"Some word text.\xff", 0, 5, 9, false},
        {"Some word text.\xc3", 0, 5, 9, false},
        {"Some important text.", 0, 6, 14, true},
        {"Some \\emph{important} text.", 1, 0, 9, true},

        {"\\format{Some important text.}", 0, 5, 14, false},
        {"Some \\* text.", 1, 0, 1, true},
        {"Some\ntext.", 1, 0, 1, true},
        {"Some word \\emph{text.\xff}", 0, 0, 1, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].bytes, strlen(cases[i].bytes)));
        litryn_editor_range_action_request request = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .view = f.view,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = strlen(cases[i].bytes),
            .visual = {.start = {.kind = LITRYN_EDITOR_VISUAL_RUN,
                                 .index = cases[i].run,
                                 .display_byte_offset = cases[i].start},
                       .end = {.kind = LITRYN_EDITOR_VISUAL_RUN,
                               .index = cases[i].run,
                               .display_byte_offset = cases[i].end}},
            .operation = LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER,
            .as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_STRONG,
            .as.wrapper.state = LITRYN_AUTHORED_EDIT_WRAPPER_ON};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement formatting_work;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     &formatting_work) == LITRYN_OK);
        CHECK(disposition == (cases[i].prepared ? LITRYN_AUTHORED_EDIT_PREPARED
                                                : LITRYN_AUTHORED_EDIT_UNSUPPORTED));
        if (i == 10)
        {
            CHECK(formatting_work.formatting_boundaries.bytes_decoded == 16 &&
                  formatting_work.formatting_boundaries.scalars_emitted == 15 &&
                  formatting_work.authored_edit.allocation_calls == 0);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        request.expected_revision = 2;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) != LITRYN_OK);
        request.expected_revision = 1;
        request.visual.end.index++;
        const litryn_result cross_status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, NULL);
        /* Different displayed runs can share one Text. Escaped punctuation
         * followed by its literal suffix is now a supported formatting range. */
        CHECK(request.visual.end.index >= litryn_editor_view_run_count(f.view)
                  ? cross_status == LITRYN_ERROR_INVALID_ARGUMENT
                  : cross_status == LITRYN_OK &&
                        disposition == ((i == 8 || i == 9) ? LITRYN_AUTHORED_EDIT_PREPARED
                                                           : LITRYN_AUTHORED_EDIT_UNSUPPORTED));
        if (cross_status == LITRYN_OK)
            litryn_authored_text_edit_plan_destroy(plan);
        action_fixture other;
        CHECK(fixture_build(&other, cases[i].bytes, strlen(cases[i].bytes)));
        request.view = other.view;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        request.view = f.view;
        request.source = other.source;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        fixture_destroy(&other);
        fixture_destroy(&f);
    }
    return true;
}

static bool immutable_transition(action_fixture *f, action_fixture *frozen,
                                 litryn_authored_text_edit_plan *plan, const char *after)
{
    litryn_text_transition transition;
    CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
    bool changed = false, equal = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f->source, &changed) == LITRYN_OK && changed);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK &&
          litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    litryn_authored_result *old_result = f->authored;
    litryn_authored_sidecar *old_sidecar = f->sidecar;
    litryn_editor_view *old_view = f->view;
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *next_sidecar = NULL;
    CHECK(litryn_authored_update(old_result, old_sidecar, f->source, f->syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence, &next,
                                 &next_sidecar, NULL) == LITRYN_OK);
    f->authored = next;
    f->sidecar = next_sidecar;
    f->view = NULL;
    CHECK(fixture_make_view(f) && oracle_equal(f, after, strlen(after)));
    CHECK(litryn_authored_result_equal(old_result, frozen->authored, &equal) == LITRYN_OK && equal);
    /* Read-only oracle comparison uses the unchanged matching source entry;
     * editing with this old view is separately forbidden by current identity. */
    CHECK(editor_views_equal(old_view, frozen->view, old_result, frozen->authored, frozen->source,
                             (litryn_source_id){SOURCE_ID}));
    const litryn_editor_view_request current = {f->source,
                                                f->syntax,
                                                f->authored,
                                                {SOURCE_ID},
                                                litryn_source_revision(f->source),
                                                litryn_source_length(f->source)};
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement preparation;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f->view, &current,
                                                &prepared, &preparation) == LITRYN_OK);
    if (preparation.disposition == LITRYN_EDITOR_VIEW_PREPARED)
    {
        CHECK(editor_views_equal(f->view, prepared, f->authored, f->authored, f->source,
                                 (litryn_source_id){SOURCE_ID}));
        CHECK(preparation.retain_calls != 0);
    }
    else
    {
        CHECK(prepared == NULL &&
              preparation.reason == LITRYN_EDITOR_VIEW_PREPARATION_CROSS_PARAGRAPH_FLOW);
        CHECK(litryn_editor_view_block_count(f->view) == 2);
    }
    litryn_editor_view_destroy(prepared);
    for (size_t i = 1; i <= preparation.retain_calls; ++i)
    {
        test_allocator_state failure = {0};
        litryn_editor_view *out = (litryn_editor_view *)(uintptr_t)1;
        CHECK(litryn_editor_view_test_prepare_retain(test_allocator_make(&failure), f->view,
                                                     &current, i, &out) == LITRYN_ERROR_LIMIT);
        CHECK(out == (litryn_editor_view *)(uintptr_t)1 && failure.live_count == 0 &&
              failure.allocations == failure.deallocations);
        CHECK(litryn_editor_view_test_prepare_retain(test_allocator_make(&failure), f->view,
                                                     &current, 0, &out) == LITRYN_OK);
        CHECK(litryn_editor_view_persistent_check(out) == LITRYN_OK);
        CHECK(editor_views_equal(f->view, out, f->authored, f->authored, f->source,
                                 (litryn_source_id){SOURCE_ID}));
        litryn_editor_view_destroy(out);
        CHECK(failure.live_count == 0 && failure.allocations == failure.deallocations &&
              !failure.metadata_error);
    }
    litryn_editor_view_destroy(old_view);
    litryn_authored_sidecar_destroy(old_sidecar);
    litryn_authored_result_destroy(old_result);
    litryn_syntax_evidence_destroy(evidence);
    return true;
}

#include "test_paragraph_join_action.h"
#include "test_range_deletion.h"

/* Reuses checked range fixture construction. */
#include "test_document_deletion.h"
#include "test_document_replacement.h"

/* Uses the common checked text-range fixture above. */
#include "test_document_break.h"
#include "test_range_break.h"
/* Uses the checked-range request fixture above. */
#include "test_mixed_paragraph_clear.h"
/* Independent replacement controls. */
#include "test_range_replacement.h"

#include "test_document_format.h"

#include "test_document_format_large.h"

/* Requires the real action/roundtrip fixture above. */
#include "test_formatted_paragraph.h"
#include "test_marker_cleanup.h"
#include "test_paragraph_backward.h"
#include "test_paragraph_clear.h"
#include "test_paragraph_forward.h"
#include "test_text_edge_marker.h"

static bool paragraph_position_payload(void)
{
    action_fixture fixture;
    CHECK(fixture_build(&fixture, "", 0));
    const litryn_editor_action_request request = insert_request(
        &fixture, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_PARAGRAPH_START, 0, 0}, NULL,
        1);
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
    litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK;
    litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    litryn_editor_action_resolution resolution = {
        true, {{919}, 73, 41, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}, 23};
    litryn_editor_action_resolution saved_resolution;
    memcpy(&saved_resolution, &resolution, sizeof(resolution));
    litryn_editor_action_measurement work;
    litryn_editor_action_measurement saved_work;
    memset(&work, 0x59, sizeof(work));
    memcpy(&saved_work, &work, sizeof(work));
    test_allocator_state allocation = {0};
    CHECK(litryn_editor_action_plan_create(test_allocator_make(&allocation), &request, &plan,
                                           &disposition, &capability, &edit_capability, &resolution,
                                           &work) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
          disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
          edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
          memcmp(&resolution, &saved_resolution, sizeof(resolution)) == 0 &&
          memcmp(&work, &saved_work, sizeof(work)) == 0 && allocation.attempts == 0 &&
          allocation.live_count == 0);
    CHECK(litryn_source_revision(fixture.source) == 1 && oracle_equal(&fixture, "", 0));
    fixture_destroy(&fixture);
    return true;
}

#include "test_hard_break.h"
#include "test_hard_break_partial.h"

/* The seams of an edit read in displayed text (litryn_editor_delete_validate_text_seam): kept
 * text before, typed text, kept text after, one stateful stream whose seams must be grapheme
 * boundaries. */
static bool displayed_text_seams(void)
{
    static const struct
    {
        const char *left, *payload, *right;
        bool valid;
    } rows[] = {
        {"ab", "", "cd", true},
        {"ab", "",
         "\xc3\xa5"
         "d",
         true},
        {"ab", "",
         "\xcc\x81"
         "d",
         false}, /* A combining mark joins the b. */
        {"ab", "X",
         "\xcc\x81"
         "d",
         false},                        /* Or the typed X. */
        {"ab", "\xcc\x81", "d", false}, /* A typed mark would join the b. */
        {"", "\xcc\x81", "d", true},    /* At a paragraph's start nothing before. */
        {"ab", "", "", true},
        {"", "", "\xcc\x81", true},
        {"\xf0\x9f\x87\xa9", "",
         "\xf0\x9f\x87\xb0"
         "x",
         false}, /* One indicator pairs. */
        {"\xf0\x9f\x87\xa9\xf0\x9f\x87\xb0", "", "\xf0\x9f\x87\xb8\xf0\x9f\x87\xaa", true},
        {"a\xf0\x9f\x87\xa9\xf0\x9f\x87\xb0\xf0\x9f\x87\xb8", "", "\xf0\x9f\x87\xaa", false},
        {"\xf0\x9f\x91\xa9\xe2\x80\x8d", "", "\xf0\x9f\x91\xa9", false}, /* ZWJ sequence. */
        {"\xe1\x84\x80", "", "\xe1\x85\xa1", false},                     /* Hangul L before V. */
        {"ab", "\t", "cd", true},  /* A typed tab is a space. */
        {"a\xc3", "", "b", false}, /* Not UTF-8. */
        {"ab", "x\xff", "b", false},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        bool valid = !rows[i].valid;
        litryn_editor_delete_pass_measurement work;
        CHECK(litryn_editor_delete_validate_text_seam(
                  (const unsigned char *)rows[i].left, strlen(rows[i].left),
                  (const unsigned char *)rows[i].payload, strlen(rows[i].payload),
                  (const unsigned char *)rows[i].right, strlen(rows[i].right), &valid,
                  &work) == LITRYN_OK);
        if (valid != rows[i].valid)
        {
            fprintf(stderr, "displayed seam row %zu: %d\n", i, (int)valid);
        }
        CHECK(valid == rows[i].valid);
        CHECK(work.bytes_decoded <=
              strlen(rows[i].left) + strlen(rows[i].payload) + strlen(rows[i].right));
    }
    /* Only the first scalar after the seam is read. */
    bool valid = false;
    litryn_editor_delete_pass_measurement work;
    CHECK(litryn_editor_delete_validate_text_seam((const unsigned char *)"ab", 2, NULL, 0,
                                                  (const unsigned char *)"cdefgh", 6, &valid,
                                                  &work) == LITRYN_OK &&
          valid && work.bytes_decoded == 3 && work.boundary_calls == 2);
    CHECK(litryn_editor_delete_validate_text_seam(NULL, 1, NULL, 0, NULL, 0, &valid, &work) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    printf("displayed text seams: %zu rows\n", COUNT(rows));
    return true;
}

static bool all_tests(bool full_pair)
{
    CHECK(displayed_text_seams());
    CHECK(document_break_plans() && document_break_lifetime() && document_break_refusals());
    printf("Visual edit routing and source roundtrip\n");
    CHECK(paragraph_replacement_cases() && paragraph_replacement_semantics() &&
          paragraph_replacement_work());
    CHECK(document_format_large(32, 1));
    CHECK(document_boundary_plans() && document_format_plans(false) &&
          document_format_plans(true) && document_format_storage() &&
          document_format_association() && document_format_controls() && document_format_work());
    CHECK(hard_break_partial_cases() && hard_break_partial_spelling() &&
          hard_break_partial_refusals() && hard_break_partial_unicode() &&
          hard_break_separator_boundaries() && hard_break_separator_cases() &&
          hard_break_separator_refusals() && hard_break_separator_storage() &&
          hard_break_separator_association() && hard_break_projection() && hard_break_actions() &&
          hard_break_lifetime() && hard_break_replacement() && hard_break_refusals() &&
          hard_break_validation() && line_break_separator_work(false) &&
          hard_break_whitespace_work(false) && hard_break_wrapper_work(false) &&
          range_deletion_work(false, true));
    CHECK(deletion_boundary_work(full_pair));
    CHECK(deletion_lifetime_and_edges());
    CHECK(deletion_long_cluster_and_bytes());
    CHECK(deletion_commands());
    CHECK(paragraph_join_action() && range_paragraph_break_actions() && range_break_storage());
    CHECK(formatted_outer_edge_noops() && formatted_paragraph_actions() &&
          formatted_boundary_refusals() && formatted_storage_and_work(false));
    CHECK(deletion_rejections_and_edges());
    CHECK(deletion_streaming_and_failures());
    CHECK(literal_insertions());
    CHECK(unrelated_arbitrary_bytes());
    CHECK(paragraph_breaks());
    CHECK(unsupported_actions());
    CHECK(stale_and_lifetime());
    CHECK(visual_range_actions());
    CHECK(fragment_range_work(false));
    CHECK(fragment_replacement_cases());
    CHECK(range_replacement_cases());
    CHECK((mixed_paragraph_clear_cases() && mixed_paragraph_clear_refusals() &&
           mixed_paragraph_clear_work(false) && range_deletion_cases() &&
           range_deletion_refusals() && range_deletion_unicode() && range_deletion_validation() &&
           range_deletion_lifetime() && range_deletion_work(false, false)));
    CHECK(range_replacement_refusals());
    CHECK(range_replacement_lifetime());
    CHECK(marker_cleanup_shells() && marker_cleanup_cases() &&
          marker_cleanup_projection_lifetime() && marker_cleanup_work() &&
          paragraph_backward_cases() && paragraph_correction_refusals(false) &&
          paragraph_correction_validation(false) && paragraph_correction_lifetime(false, false) &&
          paragraph_correction_work(false) && paragraph_correction_endings(false, false));
    CHECK(paragraph_clear_cases() && paragraph_clear_refusals() && paragraph_clear_validation() &&
          paragraph_clear_lifetime() && paragraph_clear_work() &&
          paragraph_transition_immutable(false, false));
    CHECK(paragraph_forward_cases() && paragraph_correction_refusals(true) &&
          paragraph_correction_validation(true) && paragraph_correction_lifetime(true, false) &&
          paragraph_correction_work(true) && paragraph_correction_endings(true, false) &&
          paragraph_transition_immutable(true, false) && paragraph_correction_domains() &&
          paragraph_correction_seams(false, false));
    CHECK(text_edge_marker_cases() && text_edge_marker_refusals() &&
          text_edge_marker_validation() && text_edge_marker_work(false) &&
          paragraph_correction_endings(false, true) && paragraph_correction_endings(true, true) &&
          paragraph_correction_seams(true, false) && paragraph_correction_seams(true, true) &&
          paragraph_correction_lifetime(false, true) && paragraph_correction_lifetime(true, true) &&
          paragraph_transition_immutable(true, true));
    CHECK(paragraph_position_payload());
    CHECK(operational_request_failures());
    CHECK(source_noop_and_reverse_failures());
    CHECK(visual_action_histories());
    CHECK(allocation_failures());
    CHECK(scaling());
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--document-break") == 0)
        return document_break_plans() && document_break_lifetime() && document_break_refusals()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--document-replacement") == 0)
        return document_replacement_whitespace_boundaries() && document_replacement_plans() &&
                       document_replacement_refusals() && document_replacement_lifetime()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--document-deletion") == 0)
        return document_deletion_plans() && document_deletion_refusals() &&
                       document_deletion_lifetime() && document_deletion_structure()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--paragraph-replacement") == 0)
        return paragraph_replacement_cases() && paragraph_replacement_semantics() &&
                       paragraph_replacement_work() && range_replacement_cases() &&
                       range_replacement_refusals() && range_replacement_lifetime()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--format-allocation") == 0)
        return document_format_large(32, 1) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--document-range") == 0)
        return document_boundary_plans() && document_format_plans(false) &&
                       document_format_plans(true) && document_format_storage() &&
                       document_format_association() && document_format_controls() &&
                       document_format_work()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--mixed-paragraph-clear") == 0)
        return mixed_paragraph_clear_cases() && mixed_paragraph_clear_refusals() &&
                       mixed_paragraph_clear_work(true)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--range-break") == 0)
        return range_paragraph_break_actions() && range_break_storage() ? EXIT_SUCCESS
                                                                        : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--paragraph-join") == 0)
        return paragraph_join_action() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--paragraph-edge-noop") == 0)
        return formatted_outer_edge_noops() && text_edge_marker_cases() &&
                       text_edge_marker_refusals()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--formatted-paragraph") == 0)
        return formatted_paragraph_actions() && formatted_boundary_refusals() &&
                       formatted_storage_and_work(true)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;

    if (argc == 2 && strcmp(argv[1], "--hard-break-partial") == 0)
        return hard_break_partial_cases() && hard_break_partial_spelling() &&
                       hard_break_partial_refusals() && hard_break_partial_unicode() &&
                       hard_break_partial_mixed_range() && hard_break_partial_storage() &&
                       hard_break_partial_work(true)
                   ? 0
                   : 1;
    if (argc == 2 && strcmp(argv[1], "--line-break-separator") == 0)
        return hard_break_separator_boundaries() && hard_break_separator_cases() &&
                       hard_break_separator_refusals() && hard_break_separator_storage() &&
                       hard_break_separator_association() && line_break_separator_work(true)
                   ? 0
                   : 1;
    if (argc == 2 && strcmp(argv[1], "--hard-break") == 0)
    {
        return (hard_break_projection() && hard_break_actions() && hard_break_lifetime() &&
                hard_break_replacement() && hard_break_refusals() && hard_break_validation() &&
                hard_break_whitespace_work(true) && hard_break_wrapper_work(true) &&
                range_deletion_work(true, true))
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--range-deletion") == 0)
        return (range_deletion_cases() && range_deletion_refusals() && range_deletion_unicode() &&
                range_deletion_validation() && range_deletion_lifetime() &&
                range_deletion_work(true, false))
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--text-edge-marker") == 0)
    {
        return text_edge_marker_cases() && text_edge_marker_refusals() &&
                       text_edge_marker_validation() && text_edge_marker_work(true) &&
                       paragraph_correction_endings(false, true) &&
                       paragraph_correction_endings(true, true) &&
                       paragraph_correction_seams(true, false) &&
                       paragraph_correction_seams(true, true) &&
                       paragraph_correction_lifetime(false, true) &&
                       paragraph_correction_lifetime(true, true) &&
                       paragraph_transition_immutable(true, true)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--paragraph-forward") == 0)
    {
        return paragraph_forward_cases() && paragraph_correction_refusals(true) &&
                       paragraph_correction_validation(true) &&
                       paragraph_correction_lifetime(true, false) &&
                       paragraph_correction_work(true) &&
                       paragraph_correction_endings(true, false) &&
                       paragraph_transition_immutable(true, false) &&
                       paragraph_correction_domains() && paragraph_correction_seams(false, false)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--paragraph-clear") == 0)
    {
        return paragraph_clear_cases() && paragraph_clear_refusals() &&
                       paragraph_clear_validation() && paragraph_clear_lifetime() &&
                       paragraph_clear_work() && paragraph_transition_immutable(false, false)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--paragraph-backward") == 0)
    {
        return marker_cleanup_shells() && marker_cleanup_cases() &&
                       marker_cleanup_projection_lifetime() && marker_cleanup_work() &&
                       paragraph_backward_cases() && paragraph_correction_refusals(false) &&
                       paragraph_correction_validation(false) &&
                       paragraph_correction_lifetime(false, false) &&
                       paragraph_correction_work(false) &&
                       paragraph_correction_endings(false, false)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--position-validation") == 0)
    {
        return paragraph_position_payload() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--fragment-range-work") == 0)
        return fragment_range_work(true) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--deletion-negative-control") == 0)
    {
        return deletion_negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
    {
        return negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (!document_deletion_plans() || !document_deletion_refusals() ||
        !document_deletion_lifetime() || !document_deletion_structure() ||
        !document_replacement_whitespace_boundaries() || !document_replacement_plans() ||
        !document_replacement_refusals() || !document_replacement_lifetime())
        return EXIT_FAILURE;
    const bool full_pair = argc == 2 && strcmp(argv[1], "--full-pair") == 0;
    if (argc != 1 && !full_pair)
    {
        return EXIT_FAILURE;
    }
    return all_tests(full_pair) ? EXIT_SUCCESS : EXIT_FAILURE;
}
