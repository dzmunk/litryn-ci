#include "authored_check.h"
#include "authored_update.h"
#include "editor_caret.h"
#include "editor_view.h"
#include "editor_view_persistent.h"
#include "test.h"
#include "test_editor_view_check.h"
#include "test_syntax_check.h"

#include "litryn/change.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <stdlib.h>
#include <string.h>

#define SOURCE_ID UINT64_C(11101)
#define COUNT(values) (sizeof(values) / sizeof((values)[0]))

typedef struct view_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} view_fixture;

static void fixture_destroy(view_fixture *fixture)
{
    litryn_authored_sidecar_destroy(fixture->sidecar);
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (view_fixture){0};
}

static bool fixture_build(view_fixture *fixture, const void *bytes, size_t length, bool reusable)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (view_fixture){0};
    CHECK(litryn_source_create(allocator, bytes, length, &fixture->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &fixture->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture->tokens, fixture->source,
                                  litryn_source_revision(fixture->source)) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens,
                                   litryn_source_revision(fixture->source)) == LITRYN_OK);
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
    return true;
}

static litryn_editor_view_request request_for(const view_fixture *fixture)
{
    return (litryn_editor_view_request){
        fixture->source,
        fixture->syntax,
        fixture->authored,
        {SOURCE_ID},
        litryn_source_revision(fixture->source),
        litryn_source_length(fixture->source),
    };
}

static bool create_view(const view_fixture *fixture, litryn_editor_view **out)
{
    const litryn_editor_view_request request = request_for(fixture);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, out) == LITRYN_OK);
    return true;
}

static bool expect_origin(litryn_authored_origin origin, size_t start, size_t length,
                          litryn_authored_origin_role role)
{
    if (origin.source_entry != 0 || origin.start != start || origin.length != length ||
        origin.role != role)
    {
        fprintf(stderr, "origin actual=%u:%zu+%zu role=%d expected=%zu+%zu role=%d\n",
                (unsigned int)origin.source_entry, origin.start, origin.length, (int)origin.role,
                start, length, (int)role);
    }
    CHECK(origin.source_entry == 0 && origin.start == start && origin.length == length &&
          origin.role == role);
    return true;
}

static bool expect_block(const litryn_editor_view *view, size_t index,
                         litryn_editor_view_block_kind kind, size_t start, size_t length,
                         size_t first_run, size_t run_count)
{
    litryn_editor_view_block block;
    CHECK(litryn_editor_view_block_at(view, index, &block) == LITRYN_OK);
    CHECK(block.kind == kind && block.has_whole_origin && block.first_run == first_run &&
          block.run_count == run_count);
    if (kind != LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED)
    {
        CHECK(block.empty == (run_count == 0));
    }
    CHECK(expect_origin(block.whole_origin, start, length, LITRYN_AUTHORED_ORIGIN_WHOLE));
    if (kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
    {
        CHECK(litryn_authored_handle_equal(block.owner, block.paragraph));
    }
    else if (kind != LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED && run_count != 0)
    {
        CHECK(litryn_authored_handle_is_valid(block.paragraph));
    }
    return true;
}

static bool expect_run(const litryn_editor_view *view, const view_fixture *fixture, size_t index,
                       size_t block, litryn_authored_text_fragment_kind kind, size_t start,
                       size_t length, const char *visible,
                       litryn_authored_profile_mark_value strong,
                       litryn_authored_profile_mark_value emphasis)
{
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_at(view, index, &run) == LITRYN_OK);
    CHECK(run.block == block && litryn_authored_handle_is_valid(run.text) &&
          run.fragment.kind == kind);
    litryn_authored_origin_role role = LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT;
    if (kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
    {
        role = LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR;
    }
    else if (kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
    {
        role = LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE;
    }
    CHECK(expect_origin(run.fragment.origin, start, length, role));
    CHECK(run.strong.value == strong && run.emphasis.value == emphasis);
    if (kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
    {
        CHECK(run.fragment.has_secondary_origin);
        CHECK(expect_origin(run.fragment.secondary_origin, start + 1, 1,
                            LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE));
    }
    unsigned char bytes[128];
    size_t output_length = SIZE_MAX;
    litryn_editor_view_text_measurement measurement = {0};
    CHECK(strlen(visible) <= sizeof(bytes));
    CHECK(litryn_editor_view_copy_run_text(
              view, index, fixture->source, (litryn_source_id){SOURCE_ID},
              litryn_source_revision(fixture->source), litryn_source_length(fixture->source), bytes,
              sizeof(bytes), &output_length, &measurement) == LITRYN_OK);
    CHECK(output_length == strlen(visible) && memcmp(bytes, visible, output_length) == 0 &&
          measurement.output_bytes == output_length);
    CHECK(measurement.source_bytes_read ==
          (kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ? length : 0));
    return true;
}

static bool plain_variants(void)
{
    const char implicit[] = "First.\n\nSecond.\n";
    const char explicit_source[] = "\\document\n\nFirst.\n\nSecond.\n \n";
    for (size_t reusable = 0; reusable < 2; ++reusable)
    {
        for (size_t configured_root = 0; configured_root < 2; ++configured_root)
        {
            const char *source = configured_root != 0 ? explicit_source : implicit;
            const size_t base = configured_root != 0 ? 11 : 0;
            view_fixture fixture;
            CHECK(fixture_build(&fixture, source, strlen(source), reusable != 0));
            litryn_editor_view *view = NULL;
            CHECK(create_view(&fixture, &view));
            CHECK(litryn_editor_view_version(view) == LITRYN_EDITOR_VIEW_VERSION &&
                  litryn_editor_view_block_count(view) == 2 &&
                  litryn_editor_view_run_count(view) == 2);
            CHECK(expect_block(view, 0, LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH, base, 7, 0, 1));
            CHECK(expect_block(view, 1, LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH, base + 8, 8, 1, 1));
            CHECK(expect_run(view, &fixture, 0, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, base, 6,
                             "First.", LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                             LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
            CHECK(expect_run(view, &fixture, 1, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, base + 8, 7,
                             "Second.", LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                             LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
            const litryn_editor_view_measurement measurement = litryn_editor_view_measure(view);
            CHECK(measurement.active_children_inspected == 2 + configured_root &&
                  measurement.profile_projections_attempted == 2 &&
                  measurement.supported_blocks == 2 && measurement.blocks_emitted == 2 &&
                  measurement.runs_emitted == 2 && measurement.live_bytes != 0);
            litryn_editor_view_destroy(view);
            fixture_destroy(&fixture);
        }
    }
    return true;
}

static bool marks_and_suppliers(void)
{
    const char source[] =
        "Plain \\strong{bold} and \\emph{em} and \\strong{gone}.\n\n"
        "\\format(font-weight: 700){outer \\format(font-weight: 400, italic: true){inner} tail}\n";
    view_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_editor_view_block_count(view) == 2 && litryn_editor_view_run_count(view) == 10);
    CHECK(expect_block(view, 0, LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH, 0, 53, 0, 7));
    CHECK(expect_run(view, &fixture, 0, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 0, 6, "Plain ",
                     LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                     LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_run(view, &fixture, 1, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 14, 4, "bold",
                     LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_run(view, &fixture, 3, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 30, 2, "em",
                     LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED, LITRYN_AUTHORED_PROFILE_MARK_TRUE));
    CHECK(expect_run(view, &fixture, 5, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 46, 4, "gone",
                     LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_editor_view_run wrapper;
    CHECK(litryn_editor_view_run_at(view, 1, &wrapper) == LITRYN_OK &&
          wrapper.strong.has_supplier && wrapper.strong.origin.start == 6 &&
          wrapper.strong.origin.length == 13);
    CHECK(litryn_editor_view_run_at(view, 3, &wrapper) == LITRYN_OK &&
          wrapper.emphasis.has_supplier && wrapper.emphasis.origin.start == 24 &&
          wrapper.emphasis.origin.length == 9);
    CHECK(litryn_editor_view_run_at(view, 5, &wrapper) == LITRYN_OK);

    const size_t style = 54;
    CHECK(expect_block(view, 1, LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH, style,
                       sizeof(source) - 1 - style, 7, 3));
    CHECK(expect_run(view, &fixture, 7, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 80, 6, "outer ",
                     LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    CHECK(expect_run(view, &fixture, 8, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 126, 5, "inner",
                     LITRYN_AUTHORED_PROFILE_MARK_FALSE, LITRYN_AUTHORED_PROFILE_MARK_TRUE));
    CHECK(expect_run(view, &fixture, 9, 1, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 132, 5, " tail",
                     LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    litryn_editor_view_run outer;
    litryn_editor_view_run inner;
    litryn_editor_view_run tail;
    CHECK(litryn_editor_view_run_at(view, 7, &outer) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 8, &inner) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 9, &tail) == LITRYN_OK);
    CHECK(outer.strong.has_supplier && outer.strong.origin.start == 75 &&
          outer.strong.origin.length == 3);
    CHECK(inner.strong.has_supplier && inner.strong.origin.start == 107 &&
          inner.strong.origin.length == 3 && inner.emphasis.has_supplier &&
          inner.emphasis.origin.start == 120 && inner.emphasis.origin.length == 4);
    CHECK(tail.strong.has_supplier && tail.strong.origin.start == 75);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool fragments_and_whitespace(void)
{
    const struct
    {
        const char *source;
        size_t soft_start;
        size_t soft_length;
    } cases[] = {{"\\format{a\nb \\*}\n", 9, 1},
                 {"\\format{a\r\nb \\*}\n", 9, 2},
                 {"\\format{a\rb \\*}\r", 9, 1}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        view_fixture fixture;
        CHECK(fixture_build(&fixture, cases[i].source, strlen(cases[i].source), false));
        litryn_editor_view *view = NULL;
        CHECK(create_view(&fixture, &view));
        CHECK(litryn_editor_view_block_count(view) == 1 && litryn_editor_view_run_count(view) == 4);
        CHECK(expect_run(view, &fixture, 0, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 8, 1, "a",
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        CHECK(expect_run(view, &fixture, 1, 0, LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE,
                         cases[i].soft_start, cases[i].soft_length, " ",
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        const size_t b_start = cases[i].soft_start + cases[i].soft_length;
        CHECK(expect_run(view, &fixture, 2, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, b_start, 2, "b ",
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        CHECK(expect_run(view, &fixture, 3, 0, LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION,
                         b_start + 2, 2, "*", LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                         LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool unresolved_invocations(void)
{
    view_fixture fixture;
    litryn_editor_view *view = NULL;
    litryn_editor_view_block construct;
    const char declarations[] = "\\get(base)\n\nText.\n";
    CHECK(fixture_build(&fixture, declarations, sizeof(declarations) - 1, false));
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_editor_view_block_count(view) == 2 && litryn_editor_view_run_count(view) == 1);
    CHECK(expect_block(view, 0, LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED, 0, 10, 0, 0));
    CHECK(expect_block(view, 1, LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH, 12, 6, 0, 1));
    CHECK(litryn_editor_view_measure(view).active_children_inspected == 2 &&
          litryn_editor_view_measure(view).profile_projections_attempted == 2);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);

    const char malformed[] = "Before.\n\n\\format(font-weight: 700){broken\n";
    CHECK(fixture_build(&fixture, malformed, sizeof(malformed) - 1, false));
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_editor_view_block_count(view) == 2);
    CHECK(litryn_editor_view_block_at(view, 1, &construct) == LITRYN_OK &&
          construct.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED &&
          construct.unsupported_reason == LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_REJECTED);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool association_compaction_and_lifetime(void)
{
    const char before[] = "old\n";
    const char replacement[] = "Text";
    const litryn_source_edit edit = {0, 3, replacement, sizeof(replacement) - 1};
    view_fixture fixture;
    CHECK(fixture_build(&fixture, before, sizeof(before) - 1, false));
    fixture_destroy(&fixture);

    CHECK(fixture_build(&fixture, before, sizeof(before) - 1, false));
    litryn_editor_view_request stale = request_for(&fixture);
    stale.expected_revision = 2;
    litryn_editor_view *sentinel = (litryn_editor_view *)(uintptr_t)1;
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &stale, &sentinel) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          sentinel == (litryn_editor_view *)(uintptr_t)1);
    stale = request_for(&fixture);
    stale.source_id.value += 1;
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &stale, &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_editor_view *)(uintptr_t)1);
    stale = request_for(&fixture);
    ++stale.expected_length;
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &stale, &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_editor_view *)(uintptr_t)1);
    litryn_source *wrong_source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "wrong", 5, &wrong_source) == LITRYN_OK);
    stale = request_for(&fixture);
    stale.source = wrong_source;
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &stale, &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_editor_view *)(uintptr_t)1);
    litryn_source_destroy(wrong_source);
    fixture_destroy(&fixture);

    *(&fixture) = (view_fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), before, sizeof(before) - 1,
                               &fixture.source) == LITRYN_OK);
    CHECK(litryn_source_apply(fixture.source, 1, &edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &fixture.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &fixture.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture.tokens, fixture.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture.syntax, fixture.source, fixture.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), fixture.source, fixture.syntax,
                                     (litryn_source_id){SOURCE_ID},
                                     &fixture.authored) == LITRYN_OK);
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_source_compact(fixture.source, 2) == LITRYN_OK);
    litryn_syntax_tree_destroy(fixture.syntax);
    litryn_token_stream_destroy(fixture.tokens);
    fixture.syntax = NULL;
    fixture.tokens = NULL;
    CHECK(expect_run(view, &fixture, 0, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 0, 4, "Text",
                     LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                     LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    unsigned char too_small[3];
    size_t needed = 0;
    CHECK(litryn_editor_view_copy_run_text(view, 0, fixture.source, (litryn_source_id){SOURCE_ID},
                                           2, 5, NULL, 0, &needed, NULL) == LITRYN_OK &&
          needed == 4);
    CHECK(litryn_editor_view_copy_run_text(view, 0, fixture.source, (litryn_source_id){SOURCE_ID},
                                           2, 5, too_small, sizeof(too_small), &needed,
                                           NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_editor_view_copy_run_text(
              view, 0, fixture.source, (litryn_source_id){SOURCE_ID + 1}, 2, 5, too_small,
              sizeof(too_small), &needed, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_apply(fixture.source, 2, &edit, 0) == LITRYN_OK);
    const litryn_source_edit change = {0, 1, "X", 1};
    CHECK(litryn_source_apply(fixture.source, 2, &change, 1) == LITRYN_OK);
    unsigned char bytes[8];
    size_t length = 0;
    CHECK(litryn_editor_view_copy_run_text(view, 0, fixture.source, (litryn_source_id){SOURCE_ID},
                                           2, 5, bytes, sizeof(bytes), &length,
                                           NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_source_destroy(fixture.source);
    fixture.source = NULL;
    litryn_editor_view_block block;
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_block_at(view, 0, &block) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 0, &run) == LITRYN_OK &&
          block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH && run.fragment.origin.start == 0);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool rebuild_after_incremental_edit(void)
{
    const char before[] = "One \\strong{old}.\n\n\\blankline{}\n";
    const char after[] = "One \\strong{new}.\n\n\\blankline{}\n";
    view_fixture current;
    CHECK(fixture_build(&current, before, sizeof(before) - 1, true));
    litryn_editor_view *old_view = NULL;
    CHECK(create_view(&current, &old_view));
    const litryn_source_edit edit = {12, 3, "new", 3};
    const litryn_text_change change = {12, 3, 3};
    const litryn_text_transition transition = {1,       2, sizeof(before) - 1, sizeof(after) - 1,
                                               &change, 1};
    CHECK(litryn_source_apply(current.source, 1, &edit, 1) == LITRYN_OK);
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

    view_fixture next = {current.source, current.tokens, current.syntax, new_authored, new_sidecar};
    view_fixture oracle = {.source = current.source};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_token_stream_create(allocator, &oracle.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &oracle.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(oracle.tokens, oracle.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(oracle.syntax, oracle.source, oracle.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, oracle.source, oracle.syntax,
                                     (litryn_source_id){SOURCE_ID}, &oracle.authored) == LITRYN_OK);
    bool authored_equal = false;
    CHECK(litryn_authored_result_equal(next.authored, oracle.authored, &authored_equal) ==
              LITRYN_OK &&
          authored_equal);
    litryn_editor_view *next_view = NULL;
    litryn_editor_view *oracle_view = NULL;
    CHECK(create_view(&next, &next_view) && create_view(&oracle, &oracle_view));
    CHECK(editor_views_equal(next_view, oracle_view, next.authored, oracle.authored, current.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(expect_run(next_view, &next, 1, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES, 12, 3, "new",
                     LITRYN_AUTHORED_PROFILE_MARK_TRUE, LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
    unsigned char byte;
    size_t length = 0;
    CHECK(litryn_editor_view_copy_run_text(
              old_view, 0, current.source, (litryn_source_id){SOURCE_ID}, 1, sizeof(before) - 1,
              &byte, 1, &length, NULL) == LITRYN_ERROR_REVISION_MISMATCH);

    litryn_editor_view_destroy(old_view);
    litryn_editor_view_destroy(next_view);
    litryn_editor_view_destroy(oracle_view);
    litryn_authored_sidecar_destroy(current.sidecar);
    litryn_authored_result_destroy(current.authored);
    current.sidecar = NULL;
    current.authored = NULL;
    oracle.source = NULL;
    fixture_destroy(&oracle);
    fixture_destroy(&next);
    return true;
}

static bool allocation_failures(void)
{
    const char source[] = "One \\strong{two}.\n\n\\blankline{}\n\n\\format(italic: true){three}\n\n"
                          "Hello \\strong(a: 1\nb: 2){world}\n\n"
                          "Hello \\format{before \\strong after} tail\n\n"
                          "Hello \\strong{Litryn — café λ 😀 *.\n\n\\blankline{}\ntest";
    view_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    const litryn_editor_view_request request = request_for(&fixture);
    test_allocator_state baseline = {0};
    litryn_editor_view *view = NULL;
    CHECK(litryn_editor_view_create(test_allocator_make(&baseline), &request, &view) == LITRYN_OK);
    const size_t attempts = baseline.attempts;
    litryn_editor_view_destroy(view);
    CHECK(baseline.live_count == 0 && baseline.allocations == baseline.deallocations &&
          !baseline.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {0};
        state.fail_on_attempt = fail;
        litryn_editor_view *out = (litryn_editor_view *)(uintptr_t)1;
        CHECK(litryn_editor_view_create(test_allocator_make(&state), &request, &out) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              out == (litryn_editor_view *)(uintptr_t)1);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_editor_view_create(test_allocator_make(&state), &request, &out) == LITRYN_OK);
        CHECK(litryn_editor_view_recovery_count(out) != 0);
        litryn_editor_view_destroy(out);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
    }
    fixture_destroy(&fixture);
    return true;
}

static bool scale_case(size_t count, size_t *out_allocated)
{
    CHECK(count <= (SIZE_MAX - 1) / 3);
    const size_t length = count * 3;
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        memcpy(source + i * 3, "x\n\n", 3);
    }
    view_fixture fixture;
    CHECK(fixture_build(&fixture, source, length, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    const litryn_editor_view_measurement measurement = litryn_editor_view_measure(view);
    CHECK(litryn_editor_view_block_count(view) == count &&
          litryn_editor_view_run_count(view) == count &&
          measurement.active_children_inspected == count &&
          measurement.profile_projections_attempted == count &&
          measurement.blocks_emitted == count && measurement.runs_emitted == count);
    printf("view-scale paragraphs=%zu blocks=%zu runs=%zu allocations=%zu bytes=%zu "
           "profile-allocations=%zu profile-bytes=%zu\n",
           count, measurement.blocks_emitted, measurement.runs_emitted,
           measurement.allocation_calls, measurement.allocated_bytes,
           measurement.transient_profile_allocation_calls,
           measurement.transient_profile_allocated_bytes);
    *out_allocated = measurement.allocated_bytes;
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, length, 1);
    return true;
}

static bool linear_scale(void)
{
    const size_t counts[] = {1000, 8000, 32000};
    size_t previous = 0;
    for (size_t i = 0; i < COUNT(counts); ++i)
    {
        size_t allocated;
        CHECK(scale_case(counts[i], &allocated));
        CHECK(allocated > previous);
        previous = allocated;
    }
    return true;
}

static bool long_text_metadata(void)
{
    const size_t text_length = 128u * 1024u;
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), text_length + 1, 1, (void **)&source) ==
          LITRYN_OK);
    memset(source, 'a', text_length);
    source[text_length] = '\n';
    view_fixture fixture;
    CHECK(fixture_build(&fixture, source, text_length + 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    const litryn_editor_view_measurement measurement = litryn_editor_view_measure(view);
    CHECK(litryn_editor_view_block_count(view) == 1 && litryn_editor_view_run_count(view) == 1 &&
          measurement.blocks_emitted == 1 && measurement.runs_emitted == 1 &&
          measurement.live_bytes < 8192);
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_at(view, 0, &run) == LITRYN_OK &&
          run.fragment.origin.length == text_length);
    printf("view-long-text bytes=%zu blocks=%zu runs=%zu live=%zu\n", text_length,
           measurement.blocks_emitted, measurement.runs_emitted, measurement.live_bytes);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, text_length + 1, 1);
    return true;
}

static bool negative_control(void)
{
    const char source[] = "Text.\n";
    view_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_at(view, 0, &run) == LITRYN_OK);
    const bool wrong_origin_matched = run.fragment.origin.start == 1;
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return wrong_origin_matched;
}

static bool recovery_histories(void)
{
    const char *initials[] = {"Hello \\strong{Litryn — café λ 😀 *.\n\n\\blankline{}\ntest",
                              "Hello \\strong(a: 1\nb: 2){world}",
                              "Hello \\format{before \\strong after} tail"};
    for (size_t history = 0; history < COUNT(initials); ++history)
    {
        const char *initial = initials[history];
        view_fixture current;
        CHECK(fixture_build(&current, initial, strlen(initial), true));
        litryn_editor_view *view = NULL;
        CHECK(create_view(&current, &view));
        const size_t before_blank = strlen("Hello \\strong{Litryn — café λ 😀 *.");
        for (size_t step = 0; step < 6; ++step)
        {
            const size_t old_length = litryn_source_length(current.source);
            const litryn_u64 revision = litryn_source_revision(current.source);
            const bool insert = step % 2 == 0;
            const size_t position = step < 2 ? before_blank : old_length - (insert ? 0 : 1);
            litryn_source_edit edit = {position, insert ? 0 : 1, "}", insert ? 1 : 0};
            if (history == 1)
                edit = (litryn_source_edit){13, insert ? 11 : 0, "(a: 1\nb: 2)", insert ? 0 : 11};
            if (history == 2)
                edit = (litryn_source_edit){26, insert ? 0 : 7, "{fixed}", insert ? 7 : 0};
            const litryn_text_change change = {edit.start, edit.delete_length, edit.insert_length};
            const litryn_text_transition transition = {
                revision,   revision + 1,
                old_length, old_length - edit.delete_length + edit.insert_length,
                &change,    1};
            CHECK(litryn_source_apply(current.source, revision, &edit, 1) == LITRYN_OK);
            if (step == 2)
                CHECK(litryn_source_compact(current.source, revision + 1) == LITRYN_OK);
            CHECK(litryn_token_stream_update(current.tokens, current.source, &transition) ==
                  LITRYN_OK);
            litryn_syntax_evidence *evidence = NULL;
            CHECK(litryn_syntax_tree_update_evidenced(current.syntax, current.source,
                                                      current.tokens, &transition,
                                                      &evidence) == LITRYN_OK);
            view_fixture next = {
                .source = current.source, .tokens = current.tokens, .syntax = current.syntax};
            CHECK(litryn_authored_update(current.authored, current.sidecar, current.source,
                                         current.syntax, (litryn_source_id){SOURCE_ID}, &transition,
                                         evidence, &next.authored, &next.sidecar,
                                         NULL) == LITRYN_OK);
            litryn_syntax_evidence_destroy(evidence);
            view_fixture oracle = {.source = current.source};
            CHECK(litryn_token_stream_create(litryn_allocator_system(), &oracle.tokens) ==
                  LITRYN_OK);
            CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &oracle.syntax) ==
                  LITRYN_OK);
            CHECK(litryn_token_stream_lex(oracle.tokens, oracle.source, revision + 1) == LITRYN_OK);
            CHECK(litryn_syntax_tree_parse(oracle.syntax, oracle.source, oracle.tokens,
                                           revision + 1) == LITRYN_OK);
            unsigned char bytes[256];
            CHECK(litryn_source_copy(current.source, revision + 1, 0, transition.new_length,
                                     bytes) == LITRYN_OK);
            CHECK(test_syntax_check(next.syntax, next.source, next.tokens, bytes,
                                    transition.new_length));
            CHECK(test_syntax_equal(next.syntax, oracle.syntax));
            CHECK(litryn_authored_lower_full(litryn_allocator_system(), oracle.source,
                                             oracle.syntax, (litryn_source_id){SOURCE_ID},
                                             &oracle.authored) == LITRYN_OK);
            bool equal = false;
            CHECK(litryn_authored_result_equal(next.authored, oracle.authored, &equal) ==
                      LITRYN_OK &&
                  equal);
            litryn_editor_view *new_view = NULL;
            litryn_editor_view *full_view = NULL;
            CHECK(create_view(&next, &new_view) && create_view(&oracle, &full_view));
            CHECK(editor_views_equal(new_view, full_view, next.authored, oracle.authored,
                                     current.source, (litryn_source_id){SOURCE_ID}));
            CHECK((litryn_editor_view_recovery_count(new_view) == 0) == insert);
            CHECK(litryn_editor_view_block_count(new_view) == (history == 0 && step == 0 ? 3 : 1));
            litryn_editor_view_block old_block;
            CHECK(litryn_editor_view_block_at(view, 0, &old_block) == LITRYN_OK);
            CHECK(old_block.whole_origin.start == 0);
            if (old_block.recovery_count != 0)
            {
                size_t sentinel = SIZE_MAX;
                CHECK(litryn_editor_view_copy_recovery_text(
                          view, 0, current.source, (litryn_source_id){SOURCE_ID}, revision,
                          old_length, NULL, 0, &sentinel) == LITRYN_ERROR_REVISION_MISMATCH);
                CHECK(sentinel == SIZE_MAX);
            }
            litryn_editor_view_destroy(view);
            litryn_editor_view_destroy(full_view);
            litryn_authored_result_destroy(current.authored);
            litryn_authored_sidecar_destroy(current.sidecar);
            oracle.source = NULL;
            fixture_destroy(&oracle);
            current = next;
            view = new_view;
        }
        litryn_editor_view_destroy(view);
        fixture_destroy(&current);
    }
    return true;
}

static bool recovery_display(void)
{
    const struct
    {
        const char *source;
        const char *visible;
        bool source_object;
    } cases[] = {
        {"Hello \\strong{world", "Hello [unclosed \\strong]world", false},
        {"Hello \\strong{Litryn — café λ 😀 *.\n\n\\blankline{}\ntest",
         "Hello [unclosed \\strong]Litryn — café λ 😀 *.\n\n\\blankline{}\ntest", false},
        {"Hello \\strong{before \\emph{kept} after", "Hello [unclosed \\strong]before kept after",
         false},
        {"Hello \\strong{before \\blankline{} after} tail", "Hello before \\blankline{} after tail",
         true},
        {"Hello \\emph{world", "Hello [unclosed \\emph]world", false},
        {"Hello \\strong{world", "Hello [unclosed \\strong]world", false},

        {"Hello \\strong{a\\{b\\} café\r\nnext\rthird",
         "Hello [unclosed \\strong]a{b} café\r\nnext\rthird", false},
        {"Hello \\strong{`\\emph{opaque}` $ \\strong{math} $ \\lua{return '\\blankline{}'}",
         "Hello [unclosed \\strong]`opaque` $ math $ \\lua{return "
         "'\\blankline{}'}",
         false},
        {"Hello \\strong{before\n-- \\emph{comment}\nafter",
         "Hello [unclosed \\strong]before\n-- \\emph{comment}\nafter", false},

        {"Hello \\strong(a: 1\nb: 2){world}", "Hello [invalid \\strong][invalid \\strong]world",
         false},
        {"Hello \\emph(a: 1\nb: 2){world}", "Hello [invalid \\emph][invalid \\emph]world", false},
        {"Hello \\strong(a: 1\nb: 2){world}", "Hello [invalid \\strong][invalid \\strong]world",
         false},
        {"Hello \\format{before \\strong after} tail",
         "Hello before [invalid \\strong][invalid \\strong] after tail", false},
        {"Hello \\format{before \\strong{inside \\blankline{}} after} tail",
         "Hello before inside \\blankline{} after tail", true},
        {"Hello \\format{before \\strong after} tail",
         "Hello before [invalid \\strong][invalid \\strong] after tail", false},

        {"Hello \\format{before\r\n\\emph after} tail",
         "Hello before\r\n[invalid \\emph][invalid \\emph] after tail", false},
        {"Hello \\format{before\r\\strong after} tail",
         "Hello before\r[invalid \\strong][invalid \\strong] after tail", false},
        {"Hello \\format{before \\strong{world",
         "Hello [source issue]before [unclosed \\strong]world", false},
        {"Hello \\strong{\\vendor.span{opaque} \\format(a: 1){opaque} \\stylener{opaque}",
         "Hello [unclosed \\strong]\\vendor.span{opaque} \\format(a: 1){opaque} \\stylener{opaque}",
         false},
        {"Hello \\format{before `\\emph{opaque}` $ \\strong{math} $ \\lua{return '\\strong{'} "
         "\\strong after} tail",
         "Hello before `opaque` $ math $ \\lua{return '\\strong{'} "
         "[invalid \\strong][invalid \\strong] after tail",
         false},
        {"Hello \\strong{a\\space{}\\space{}b", "Hello [unclosed \\strong]a  b", false},
        {"Hello \\strong{a      b", "Hello [unclosed \\strong]a b", false},
        {"Hello \\strong{a\t \t\\space{} b", "Hello [unclosed \\strong]a   b", false},
        {"Hello \\strong{a\\space(2){kept}b",
         "Hello [unclosed \\strong]a[source issue]\\space(2){kept}b", false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        view_fixture fixture;
        CHECK(fixture_build(&fixture, cases[i].source, strlen(cases[i].source), false));
        litryn_editor_view *view = NULL;
        CHECK(create_view(&fixture, &view));
        litryn_editor_view_block block;
        CHECK(test_syntax_check(fixture.syntax, fixture.source, fixture.tokens, cases[i].source,
                                strlen(cases[i].source)));
        CHECK(litryn_editor_view_block_at(view, 0, &block) == LITRYN_OK);
        if (cases[i].source_object)
        {
            /* A valid block child is retained whole when this profile cannot
             * project it. It has no invented placement diagnostic. */
            CHECK(litryn_syntax_tree_diagnostic_count(fixture.syntax) == 0 &&
                  block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED && block.run_count == 0 &&
                  block.recovery_count == 0 && block.has_whole_origin &&
                  block.whole_origin.start == 0 &&
                  block.whole_origin.length == strlen(cases[i].source));
            litryn_editor_view_destroy(view);
            fixture_destroy(&fixture);
            continue;
        }
        CHECK(block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED && !block.empty &&
              !block.has_empty_insertion && block.run_count == 0 && block.recovery_count > 0);
        if (i == 1)
        {
            litryn_authored_handle strong;
            litryn_authored_handle nested;
            litryn_authored_handle tail;
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_child(fixture.authored, block.owner, 1, &strong) ==
                  LITRYN_OK);
            CHECK(litryn_authored_result_node(fixture.authored, strong, &info) == LITRYN_OK);
            CHECK(info.kind == LITRYN_AUTHORED_STRONG && info.child_count == 4 &&
                  (info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE) != 0);
            CHECK(litryn_authored_result_child(fixture.authored, strong, 2, &nested) == LITRYN_OK);
            CHECK(litryn_authored_result_node(fixture.authored, nested, &info) == LITRYN_OK);
            CHECK(info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && info.issue_count == 0);
            litryn_authored_construct_info construct;
            CHECK(litryn_authored_result_construct(fixture.authored, nested, &construct) ==
                      LITRYN_OK &&
                  construct.core_form == LITRYN_AUTHORED_CORE_BLANKLINE && construct.complete);
            CHECK(litryn_authored_result_child(fixture.authored, strong, 3, &tail) == LITRYN_OK);
            CHECK(litryn_authored_result_node(fixture.authored, tail, &info) == LITRYN_OK &&
                  info.kind == LITRYN_AUTHORED_TEXT);
        }
        litryn_editor_view *prepared = (litryn_editor_view *)(uintptr_t)1;
        litryn_editor_view_preparation_measurement preparation;
        const litryn_editor_view_request request = request_for(&fixture);
        CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), view, &request,
                                                    &prepared, &preparation) == LITRYN_OK);
        CHECK(prepared == (litryn_editor_view *)(uintptr_t)1 &&
              preparation.disposition == LITRYN_EDITOR_VIEW_NOT_PREPARED &&
              preparation.reason == LITRYN_EDITOR_VIEW_PREPARATION_RECOVERY);
        /* Labels/classification and all origins outlive construction-time CST. */
        litryn_syntax_tree_destroy(fixture.syntax);
        fixture.syntax = NULL;
        CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);
        unsigned char displayed[1024];
        size_t written = 0;
        for (size_t j = 0; j < block.recovery_count; ++j)
        {
            litryn_editor_recovery_item item;
            CHECK(litryn_editor_view_recovery_at(view, block.first_recovery + j, &item) ==
                  LITRYN_OK);
            CHECK(item.block == 0 && item.origin.source_entry == 0 &&
                  item.origin.start + item.origin.length <= strlen(cases[i].source));
            if (item.kind == LITRYN_EDITOR_RECOVERY_DIAGNOSTIC)
            {
                CHECK(item.has_issue && item.issue.has_origin);
                if (item.owner_kind == LITRYN_AUTHORED_STRONG && i < 3)
                {
                    CHECK(item.has_opener && item.opener.start == 6 && item.opener.length == 8);
                    CHECK(item.issue.origin.start == strlen(cases[i].source) &&
                          item.issue.origin.length == 0);
                }
            }
            size_t length;
            CHECK(litryn_editor_view_copy_recovery_text(
                      view, block.first_recovery + j, fixture.source, (litryn_source_id){SOURCE_ID},
                      1, strlen(cases[i].source), displayed + written,
                      sizeof(displayed) - written - 1, &length) == LITRYN_OK);
            written += length;
            if (item.kind == LITRYN_EDITOR_RECOVERY_TEXT ||
                item.kind == LITRYN_EDITOR_RECOVERY_SOURCE ||
                item.kind == LITRYN_EDITOR_RECOVERY_GAP)
            {
                if (item.kind != LITRYN_EDITOR_RECOVERY_TEXT ||
                    (item.fragment.kind != LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION &&
                     item.fragment.kind != LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE &&
                     item.fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE))
                {
                    CHECK(length == item.origin.length &&
                          memcmp(displayed + written - length, cases[i].source + item.origin.start,
                                 length) == 0);
                }
            }
        }
        displayed[written] = 0;
        if (strcmp((const char *)displayed, cases[i].visible) != 0)
            fprintf(stderr, "recovery: %s\nexpected: %s\n", displayed, cases[i].visible);
        CHECK(strcmp((const char *)displayed, cases[i].visible) == 0);
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool recovery_header_evidence(void)
{
    const char *names[] = {"strong", "emph"};
    const litryn_syntax_kind kinds[] = {LITRYN_SYNTAX_STRONG, LITRYN_SYNTAX_EMPHASIS,
                                        LITRYN_SYNTAX_STRONG};
    for (size_t k = 0; k < COUNT(names); ++k)
    {
        char source[80];
        const int n = snprintf(source, sizeof(source), "Hello \\%s(a: 1\nb: 2){world}", names[k]);
        CHECK(n > 0 && (size_t)n < sizeof(source));
        const size_t header = 7 + strlen(names[k]);
        view_fixture fixture;
        CHECK(fixture_build(&fixture, source, (size_t)n, false));
        CHECK(test_syntax_check(fixture.syntax, fixture.source, fixture.tokens, source, (size_t)n));
        size_t wrapper = LITRYN_SYNTAX_NONE;
        size_t arguments = LITRYN_SYNTAX_NONE;
        size_t missing = LITRYN_SYNTAX_NONE;
        size_t opener = LITRYN_SYNTAX_NONE;
        size_t closer = LITRYN_SYNTAX_NONE;
        for (size_t i = 0; i < litryn_syntax_tree_node_count(fixture.syntax); ++i)
        {
            const litryn_syntax_node_record node = test_syntax_record(fixture.syntax, i);
            if (node.info.kind == kinds[k])
            {
                wrapper = i;
                CHECK(node.info.start == 6 && node.info.length == (size_t)n - 6 &&
                      node.info.child_count == 5);
            }
            if (node.info.kind == LITRYN_SYNTAX_ARGUMENTS)
            {
                arguments = i;
                CHECK(node.parent == wrapper && node.info.start == header &&
                      node.info.length == 11);
            }
            if (node.info.kind == LITRYN_SYNTAX_MISSING)
            {
                CHECK(missing == LITRYN_SYNTAX_NONE);
                missing = i;
                CHECK(node.parent == arguments && node.info.expected == LITRYN_SYNTAX_EXPECT_BYTE &&
                      node.info.expected_byte == ',' && node.info.start == header + 6 &&
                      node.info.length == 0);
            }
            if (node.info.kind == LITRYN_SYNTAX_TOKEN && node.info.start == header + 11)
            {
                opener = i;
                CHECK(node.parent == wrapper && node.info.length == 1 &&
                      source[node.info.start] == '{');
            }
            if (node.info.kind == LITRYN_SYNTAX_TOKEN && node.info.start == (size_t)n - 1)
            {
                closer = i;
                CHECK(node.parent == wrapper && node.info.length == 1 &&
                      source[node.info.start] == '}');
            }
        }
        CHECK(wrapper != LITRYN_SYNTAX_NONE && missing != LITRYN_SYNTAX_NONE &&
              opener != LITRYN_SYNTAX_NONE && closer != LITRYN_SYNTAX_NONE);
        CHECK(litryn_syntax_tree_diagnostic_count(fixture.syntax) == 2);
        litryn_syntax_diagnostic diagnostic;
        CHECK(litryn_syntax_tree_diagnostic(fixture.syntax, 0, &diagnostic) == LITRYN_OK &&
              diagnostic.code == LITRYN_SYNTAX_DIAG_UNEXPECTED && diagnostic.node == arguments &&
              diagnostic.start == header && diagnostic.length == 11);
        CHECK(litryn_syntax_tree_diagnostic(fixture.syntax, 1, &diagnostic) == LITRYN_OK &&
              diagnostic.code == LITRYN_SYNTAX_DIAG_MISSING && diagnostic.node == missing &&
              diagnostic.start == header + 6 && diagnostic.length == 0);
        litryn_editor_view *view = NULL;
        CHECK(create_view(&fixture, &view));
        CHECK(litryn_editor_view_recovery_count(view) == 4);
        for (size_t i = 1; i <= 2; ++i)
        {
            litryn_editor_recovery_item item;
            CHECK(litryn_editor_view_recovery_at(view, i, &item) == LITRYN_OK);
            CHECK(item.kind == LITRYN_EDITOR_RECOVERY_DIAGNOSTIC && !item.missing_closer &&
                  item.has_opener && item.opener.start == header + 11 && item.opener.length == 1 &&
                  item.origin.start == 6 && item.origin.length == (size_t)n - 6);
            CHECK(item.issue.origin.start == (i == 1 ? header : header + 6));
            litryn_authored_node_info owner;
            CHECK(litryn_authored_result_node(fixture.authored, item.owner, &owner) == LITRYN_OK &&
                  owner.entry_count == 2 && owner.child_count == 1 && owner.issue_count == 2);
        }
        litryn_editor_recovery_item world;
        CHECK(litryn_editor_view_recovery_at(view, 3, &world) == LITRYN_OK &&
              world.kind == LITRYN_EDITOR_RECOVERY_TEXT && world.origin.start == header + 12 &&
              world.origin.length == 5);
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool recovery_style_boundaries(void)
{
    const char source[] = "Hello \\format{before \\strong after} tail";
    view_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    litryn_editor_view_block block;
    CHECK(litryn_editor_view_block_at(view, 0, &block) == LITRYN_OK);
    litryn_authored_handle style;
    litryn_authored_handle body;
    litryn_authored_handle strong;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(fixture.authored, block.owner, &info) == LITRYN_OK &&
          info.child_count == 3);
    CHECK(litryn_authored_result_child(fixture.authored, block.owner, 1, &style) == LITRYN_OK);
    litryn_authored_construct_info construct;
    CHECK(litryn_authored_result_construct(fixture.authored, style, &construct) == LITRYN_OK &&
          construct.core_form == LITRYN_AUTHORED_CORE_STYLE);
    litryn_authored_entry entry;
    CHECK(litryn_authored_result_entry(fixture.authored, style, 0, &entry) == LITRYN_OK &&
          entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
    body = entry.target;
    CHECK(litryn_authored_result_node(fixture.authored, body, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_CONTENT && info.child_count == 3);
    CHECK(litryn_authored_result_child(fixture.authored, body, 1, &strong) == LITRYN_OK);
    CHECK(litryn_authored_result_node(fixture.authored, strong, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_STRONG && info.child_count == 1);
    const size_t starts[] = {0, 14, 28, 35};
    const size_t lengths[] = {6, 7, 6, 5};
    size_t text = 0;
    for (size_t i = 0; i < litryn_editor_view_recovery_count(view); ++i)
    {
        litryn_editor_recovery_item item;
        CHECK(litryn_editor_view_recovery_at(view, i, &item) == LITRYN_OK);
        if (item.kind == LITRYN_EDITOR_RECOVERY_TEXT)
        {
            CHECK(text < COUNT(starts) && item.origin.start == starts[text] &&
                  item.origin.length == lengths[text]);
            ++text;
        }
        else
        {
            CHECK(item.kind == LITRYN_EDITOR_RECOVERY_DIAGNOSTIC &&
                  litryn_authored_handle_equal(item.owner, strong) && !item.missing_closer);
        }
    }
    CHECK(text == COUNT(starts));
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    const char *excluded[] = {
        "Hello \\vendor.span{before \\strong after} tail",
        "Hello \\stylener{before \\strong after} tail",
        "Hello \\format(a: 1){before \\strong after} tail",
        "Hello \\format(a: {\\strong}){body} tail",
    };
    for (size_t i = 0; i < COUNT(excluded); ++i)
    {
        CHECK(fixture_build(&fixture, excluded[i], strlen(excluded[i]), false));
        CHECK(create_view(&fixture, &view));
        CHECK(litryn_editor_view_recovery_count(view) == 0);
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool recovery_bytes_and_associations(void)
{
    const unsigned char bytes[] = "Hello \\strong{caf\xc3\xa9 \xff\0\xe2";
    view_fixture fixture;
    CHECK(fixture_build(&fixture, bytes, sizeof(bytes) - 1, true));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    unsigned char text[64];
    size_t written = 0;
    for (size_t i = 0; i < litryn_editor_view_recovery_count(view); ++i)
    {
        litryn_editor_recovery_item item;
        CHECK(litryn_editor_view_recovery_at(view, i, &item) == LITRYN_OK);
        if (item.kind != LITRYN_EDITOR_RECOVERY_TEXT)
            continue;
        size_t n;
        CHECK(litryn_editor_view_copy_recovery_text(
                  view, i, fixture.source, (litryn_source_id){SOURCE_ID}, 1, sizeof(bytes) - 1,
                  text + written, sizeof(text) - written, &n) == LITRYN_OK);
        written += n;
    }
    const unsigned char expected[] = "Hello caf\xc3\xa9 \xff\0\xe2";
    CHECK(written == sizeof(expected) - 1 && memcmp(text, expected, written) == 0);
    CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);
    litryn_source *wrong = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &wrong) ==
          LITRYN_OK);
    size_t sentinel = SIZE_MAX;
    unsigned char unchanged = 0xa5;
    CHECK(litryn_editor_view_copy_recovery_text(view, 0, wrong, (litryn_source_id){SOURCE_ID}, 1,
                                                sizeof(bytes) - 1, &unchanged, 1,
                                                &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_editor_view_copy_recovery_text(
              view, 0, fixture.source, (litryn_source_id){SOURCE_ID + 1}, 1, sizeof(bytes) - 1,
              &unchanged, 1, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_editor_view_copy_recovery_text(
              view, 0, fixture.source, (litryn_source_id){SOURCE_ID}, 2, sizeof(bytes) - 1,
              &unchanged, 1, &sentinel) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(sentinel == SIZE_MAX && unchanged == 0xa5);
    litryn_source_destroy(wrong);
    litryn_syntax_tree_destroy(fixture.syntax);
    litryn_token_stream_destroy(fixture.tokens);
    fixture.syntax = NULL;
    fixture.tokens = NULL;
    CHECK(litryn_editor_view_copy_recovery_text(view, 0, fixture.source,
                                                (litryn_source_id){SOURCE_ID}, 1, sizeof(bytes) - 1,
                                                text, sizeof(text), &sentinel) == LITRYN_OK &&
          sentinel == 6);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

#include "test_paragraph_edges.h"

static bool all_tests(void)
{
    printf("Restricted editor presentation snapshot\n");
    CHECK(plain_variants());
    CHECK(paragraph_edges());
    CHECK(recovery_display());
    CHECK(recovery_header_evidence());
    CHECK(recovery_style_boundaries());
    CHECK(recovery_histories());
    CHECK(recovery_bytes_and_associations());
    CHECK(marks_and_suppliers());
    CHECK(fragments_and_whitespace());
    CHECK(unresolved_invocations());
    CHECK(association_compaction_and_lifetime());
    CHECK(rebuild_after_incremental_edit());
    CHECK(allocation_failures());
    CHECK(linear_scale());
    CHECK(long_text_metadata());
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--paragraph-edges") == 0)
    {
        return paragraph_edges() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
    {
        return negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc != 1)
    {
        return EXIT_FAILURE;
    }
    return all_tests() ? EXIT_SUCCESS : EXIT_FAILURE;
}
