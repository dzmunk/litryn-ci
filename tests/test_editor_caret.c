#include "authored_edit.h"
#include "authored_update.h"
#include "editor_caret.h"
#include "editor_view_internal.h"
#include "editor_view_persistent.h"
#include "syntax_evidence.h"
#include "test.h"

#include "litryn/change.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <stdlib.h>
#include <string.h>

#define SOURCE_ID UINT64_C(11102)
#define COUNT(values) (sizeof(values) / sizeof((values)[0]))

typedef struct caret_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} caret_fixture;

typedef struct expected_stop
{
    size_t display;
    size_t scalar;
    size_t source;
    litryn_authored_edit_affinity affinity;
} expected_stop;

static void fixture_destroy(caret_fixture *fixture)
{
    litryn_authored_sidecar_destroy(fixture->sidecar);
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (caret_fixture){0};
}

static bool fixture_build(caret_fixture *fixture, const void *bytes, size_t length, bool reusable)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (caret_fixture){0};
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
    return true;
}

static bool create_view(const caret_fixture *fixture, litryn_editor_view **out_view)
{
    const litryn_editor_view_request request = {
        fixture->source,
        fixture->syntax,
        fixture->authored,
        {SOURCE_ID},
        litryn_source_revision(fixture->source),
        litryn_source_length(fixture->source),
    };
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &request, out_view) == LITRYN_OK);
    return true;
}

static litryn_result create_map_with(litryn_allocator allocator, const caret_fixture *fixture,
                                     const litryn_editor_view *view, size_t run,
                                     litryn_editor_caret_map **out_map)
{
    return litryn_editor_caret_map_create(
        allocator, view, run, fixture->source, (litryn_source_id){SOURCE_ID},
        litryn_source_revision(fixture->source), litryn_source_length(fixture->source), out_map);
}

static bool expect_map(const litryn_editor_caret_map *map, size_t run, size_t block,
                       const expected_stop *expected, size_t count)
{
    CHECK(litryn_editor_caret_map_version(map) == LITRYN_EDITOR_CARET_VERSION &&
          litryn_editor_caret_map_disposition(map) == LITRYN_EDITOR_CARET_INTERACTIVE &&
          litryn_editor_caret_map_reason(map) == LITRYN_EDITOR_CARET_REASON_NONE &&
          litryn_editor_caret_map_stop_count(map) == count);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_editor_caret_stop stop;
        CHECK(litryn_editor_caret_map_stop(map, i, &stop) == LITRYN_OK);
        CHECK(stop.run == run && stop.block == block &&
              stop.display_byte_offset == expected[i].display &&
              stop.scalar_ordinal == expected[i].scalar &&
              stop.source.source_id.value == SOURCE_ID && stop.source.revision == 1 &&
              stop.source.position == expected[i].source &&
              stop.source.affinity == expected[i].affinity);
    }
    return true;
}

static bool has_display_stop(const litryn_editor_caret_map *map, size_t display)
{
    for (size_t i = 0; i < litryn_editor_caret_map_stop_count(map); ++i)
    {
        litryn_editor_caret_stop stop;
        if (litryn_editor_caret_map_stop(map, i, &stop) == LITRYN_OK &&
            stop.display_byte_offset == display)
        {
            return true;
        }
    }
    return false;
}

static bool ascii_boundaries(void)
{
    const char source[] = "abc\n";
    const expected_stop expected[] = {
        {0, 0, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        {1, 1, 1, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {2, 2, 2, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {3, 3, 3, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
    };
    for (size_t reusable = 0; reusable < 2; ++reusable)
    {
        caret_fixture fixture;
        CHECK(fixture_build(&fixture, source, sizeof(source) - 1, reusable != 0));
        litryn_editor_view *view = NULL;
        litryn_editor_caret_map *map = NULL;
        CHECK(create_view(&fixture, &view));
        CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
        CHECK(expect_map(map, 0, 0, expected, COUNT(expected)));
        const litryn_editor_caret_measurement measurement =
            litryn_editor_caret_map_measurement(map);
        CHECK(measurement.source_bytes_inspected == 6 && measurement.display_bytes == 3 &&
              measurement.scalar_stops_emitted == 4 && measurement.allocation_calls == 2 &&
              measurement.live_bytes == measurement.allocated_bytes);
        litryn_editor_caret_map_destroy(map);
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool explicit_document_boundaries(void)
{
    const char source[] = "\\document\n\nabc\n \n";
    const expected_stop expected[] = {
        {0, 0, 11, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        {1, 1, 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {2, 2, 13, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {3, 3, 14, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
    };
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, true));
    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
    CHECK(expect_map(map, 0, 0, expected, COUNT(expected)));
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool unicode_scalar_boundaries(void)
{
    const unsigned char source[] = {'A',  0xc3, 0xa9, 0xe2, 0x82, 0xac, 0xf0,
                                    0x9f, 0x98, 0x80, 'e',  0xcc, 0x81, '\n'};
    const expected_stop expected[] = {
        {0, 0, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        {1, 1, 1, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {3, 2, 3, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {6, 3, 6, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {10, 4, 10, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {11, 5, 11, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {13, 6, 13, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
    };
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source), false));
    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
    CHECK(expect_map(map, 0, 0, expected, COUNT(expected)));
    CHECK(!has_display_stop(map, 2) && !has_display_stop(map, 4) && !has_display_stop(map, 5) &&
          !has_display_stop(map, 7) && !has_display_stop(map, 8) && !has_display_stop(map, 9) &&
          !has_display_stop(map, 12));
    /* e + COMBINING ACUTE deliberately has the scalar stop at display byte 11. */
    CHECK(has_display_stop(map, 11));
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool fragment_boundaries(void)
{
    const struct
    {
        const char *source;
        size_t soft_start;
        size_t soft_length;
        size_t following_start;
    } cases[] = {
        {"a\\*b\nc\n", 4, 1, 5},
        {"a\\*b\r\nc\r\n", 4, 2, 6},
        {"a\\*b\rc\r", 4, 1, 5},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        caret_fixture fixture;
        CHECK(fixture_build(&fixture, cases[c].source, strlen(cases[c].source), false));
        litryn_editor_view *view = NULL;
        CHECK(create_view(&fixture, &view));
        CHECK(litryn_editor_view_run_count(view) == 5);

        litryn_editor_caret_map *escape = NULL;
        CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 1, &escape) == LITRYN_OK);
        const expected_stop escaped[] = {
            {0, 0, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
            {1, 1, 3, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        };
        CHECK(expect_map(escape, 1, 0, escaped, COUNT(escaped)) && !has_display_stop(escape, 2));
        litryn_editor_caret_map *literal = NULL;
        CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &literal) == LITRYN_OK);
        litryn_editor_caret_stop literal_end;
        litryn_editor_caret_stop escape_start;
        CHECK(litryn_editor_caret_map_stop(literal, 1, &literal_end) == LITRYN_OK &&
              litryn_editor_caret_map_stop(escape, 0, &escape_start) == LITRYN_OK);
        CHECK(literal_end.source.position == escape_start.source.position &&
              literal_end.source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
              escape_start.source.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);

        litryn_editor_caret_map *soft = NULL;
        CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 3, &soft) == LITRYN_OK);
        const expected_stop whitespace[] = {
            {0, 0, cases[c].soft_start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
            {1, 1, cases[c].soft_start + cases[c].soft_length, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        };
        CHECK(expect_map(soft, 3, 0, whitespace, COUNT(whitespace)));
        if (cases[c].soft_length == 2)
        {
            litryn_editor_caret_stop after;
            CHECK(litryn_editor_caret_map_stop(soft, 1, &after) == LITRYN_OK &&
                  after.source.position != cases[c].soft_start + 1);
        }

        litryn_editor_caret_map *following = NULL;
        CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 4, &following) ==
              LITRYN_OK);
        const expected_stop text[] = {
            {0, 0, cases[c].following_start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
            {1, 1, cases[c].following_start + 1, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        };
        CHECK(expect_map(following, 4, 0, text, COUNT(text)));
        litryn_editor_caret_map_destroy(following);
        litryn_editor_caret_map_destroy(soft);
        litryn_editor_caret_map_destroy(literal);
        litryn_editor_caret_map_destroy(escape);
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
    }
    return true;
}

static bool all_escaped_punctuation(void)
{
    unsigned char source[31 * 3 + 1];
    size_t length = 0;
    size_t expected_count = 0;
    for (unsigned int value = 0x21; value <= 0x7e; ++value)
    {
        const bool punctuation =
            (value >= 0x21 && value <= 0x2f) || (value >= 0x3a && value <= 0x40) ||
            (value >= 0x5b && value <= 0x60) || (value >= 0x7b && value <= 0x7e);
        if (!punctuation || value == '(') /* \( opens inline maths, not an escape. */
        {
            continue;
        }
        source[length++] = '\\';
        source[length++] = (unsigned char)value;
        source[length++] = ' ';
        ++expected_count;
    }
    source[length++] = '\n';
    CHECK(expected_count == 31 && length == sizeof(source));
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, length, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    size_t observed = 0;
    for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
    {
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(view, i, &run) == LITRYN_OK);
        if (run.fragment.kind != LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
        {
            continue;
        }
        litryn_editor_caret_map *map = NULL;
        CHECK(create_map_with(litryn_allocator_system(), &fixture, view, i, &map) == LITRYN_OK);
        litryn_editor_caret_stop before;
        litryn_editor_caret_stop after;
        CHECK(litryn_editor_caret_map_stop(map, 0, &before) == LITRYN_OK &&
              litryn_editor_caret_map_stop(map, 1, &after) == LITRYN_OK);
        CHECK(before.display_byte_offset == 0 && before.source.position == observed * 3 &&
              before.source.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
              /* `\\-` displays its soft hyphen, two bytes; the others one. */
              after.display_byte_offset == (run.fragment.value == 0x00ad ? 2u : 1u) &&
              after.source.position == observed * 3 + 2 &&
              after.source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
        litryn_editor_caret_map_destroy(map);
        ++observed;
    }
    CHECK(observed == expected_count);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool styled_run_boundaries(void)
{
    const char source[] = "plain \\strong{strong} and \\emph{em}.\n\n"
                          "\\format(font-weight: 700, italic: true){caf\xc3\xa9}\n";
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_editor_view_block_count(view) == 2 && litryn_editor_view_run_count(view) == 6);
    litryn_editor_view_run plain;
    litryn_editor_view_run strong;
    litryn_editor_view_run emphasis;
    litryn_editor_view_run style;
    CHECK(litryn_editor_view_run_at(view, 0, &plain) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 1, &strong) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 3, &emphasis) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 5, &style) == LITRYN_OK);
    CHECK(plain.fragment.origin.start == 0 && plain.fragment.origin.length == 6 &&
          strong.fragment.origin.start == 14 && strong.fragment.origin.length == 6 &&
          strong.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          emphasis.fragment.origin.start == 32 && emphasis.fragment.origin.length == 2 &&
          emphasis.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          style.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          style.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE);

    litryn_editor_caret_map *left = NULL;
    litryn_editor_caret_map *inside = NULL;
    litryn_editor_caret_map *combined = NULL;
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &left) == LITRYN_OK &&
          create_map_with(litryn_allocator_system(), &fixture, view, 1, &inside) == LITRYN_OK &&
          create_map_with(litryn_allocator_system(), &fixture, view, 5, &combined) == LITRYN_OK);
    litryn_editor_caret_stop left_end;
    litryn_editor_caret_stop inside_start;
    CHECK(litryn_editor_caret_map_stop(left, 6, &left_end) == LITRYN_OK &&
          litryn_editor_caret_map_stop(inside, 0, &inside_start) == LITRYN_OK);
    CHECK(left_end.display_byte_offset == 6 && left_end.source.position == 6 &&
          left_end.source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
          inside_start.display_byte_offset == 0 && inside_start.source.position == 14 &&
          inside_start.source.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
    CHECK(left_end.source.position != inside_start.source.position);
    CHECK(litryn_editor_caret_map_stop_count(combined) == 5);
    litryn_editor_caret_map_destroy(combined);
    litryn_editor_caret_map_destroy(inside);
    litryn_editor_caret_map_destroy(left);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool nested_mark_run(void)
{
    const char source[] =
        "\\format(italic: true){outer \\format(italic: false, font-weight: 700){inner} tail}\n";
    const char *inner_bytes = strstr(source, "inner");
    CHECK(inner_bytes != NULL);
    const size_t inner_start = (size_t)(inner_bytes - source);
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_editor_view_block_count(view) == 1 && litryn_editor_view_run_count(view) == 3);
    litryn_editor_view_run outer;
    litryn_editor_view_run inner;
    litryn_editor_view_run tail;
    CHECK(litryn_editor_view_run_at(view, 0, &outer) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 1, &inner) == LITRYN_OK &&
          litryn_editor_view_run_at(view, 2, &tail) == LITRYN_OK);
    CHECK(outer.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          outer.strong.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED &&
          inner.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_FALSE &&
          inner.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          tail.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          tail.strong.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED);
    litryn_editor_caret_map *map = NULL;
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 1, &map) == LITRYN_OK);
    litryn_editor_caret_stop first;
    litryn_editor_caret_stop last;
    CHECK(litryn_editor_caret_map_stop(map, 0, &first) == LITRYN_OK &&
          litryn_editor_caret_map_stop(map, 5, &last) == LITRYN_OK);
    CHECK(first.run == 1 && first.block == 0 && first.display_byte_offset == 0 &&
          first.source.position == inner_start &&
          first.source.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
          last.display_byte_offset == 5 && last.source.position == inner_start + 5 &&
          last.source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool empty_blocks(void)
{
    const char source[] = "\\blankline{}\n\\blankline{}\n\n\\unknown\n";
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_editor_view_block_count(view) == 3 && litryn_editor_view_run_count(view) == 0);
    const size_t positions[] = {0, 13};
    for (size_t i = 0; i < COUNT(positions); ++i)
    {
        litryn_editor_caret_disposition disposition = LITRYN_EDITOR_CARET_UNSUPPORTED;
        litryn_editor_caret_reason reason = LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_FRAGMENT;
        litryn_authored_edit_caret caret = {0};
        CHECK(litryn_editor_caret_empty_block(view, i, fixture.source,
                                              (litryn_source_id){SOURCE_ID}, 1, sizeof(source) - 1,
                                              &disposition, &reason, &caret) == LITRYN_OK);
        CHECK(disposition == LITRYN_EDITOR_CARET_INTERACTIVE &&
              reason == LITRYN_EDITOR_CARET_REASON_NONE && caret.source_id.value == SOURCE_ID &&
              caret.revision == 1 && caret.position == positions[i] &&
              caret.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
    }
    litryn_editor_caret_disposition disposition = LITRYN_EDITOR_CARET_INTERACTIVE;
    litryn_editor_caret_reason reason = LITRYN_EDITOR_CARET_REASON_NONE;
    litryn_authored_edit_caret sentinel = {{999}, 999, 999, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    CHECK(litryn_editor_caret_empty_block(view, 2, fixture.source, (litryn_source_id){SOURCE_ID}, 1,
                                          sizeof(source) - 1, &disposition, &reason,
                                          &sentinel) == LITRYN_OK);
    CHECK(disposition == LITRYN_EDITOR_CARET_UNSUPPORTED &&
          reason == LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_BLOCK && sentinel.position == 999);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);

    const char comment[] = "\\blankline(\n-- [ source-only ]\n)\n";
    CHECK(fixture_build(&fixture, comment, sizeof(comment) - 1, false));
    CHECK(create_view(&fixture, &view));
    litryn_authored_edit_caret caret = {0};
    CHECK(litryn_editor_caret_empty_block(view, 0, fixture.source, (litryn_source_id){SOURCE_ID}, 1,
                                          sizeof(comment) - 1, &disposition, &reason,
                                          &caret) == LITRYN_OK);
    /* Empty options (a comment only) make the marker invalid source: no caret on it. */
    CHECK(disposition == LITRYN_EDITOR_CARET_UNSUPPORTED);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool invalid_utf8_and_association(void)
{
    const unsigned char source[] = {'a', 0xff, 'b', '\n'};
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source), false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    litryn_editor_caret_map *map = NULL;
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
    CHECK(litryn_editor_caret_map_disposition(map) == LITRYN_EDITOR_CARET_UNSUPPORTED &&
          litryn_editor_caret_map_reason(map) == LITRYN_EDITOR_CARET_REASON_INVALID_UTF8 &&
          litryn_editor_caret_map_stop_count(map) == 0);
    const litryn_editor_caret_measurement measurement = litryn_editor_caret_map_measurement(map);
    CHECK(measurement.source_bytes_inspected == 2 && measurement.allocation_calls == 1);
    litryn_editor_caret_stop stop = {0};
    CHECK(litryn_editor_caret_map_stop(map, 0, &stop) == LITRYN_ERROR_INVALID_ARGUMENT);

    litryn_editor_caret_map *sentinel = (litryn_editor_caret_map *)(uintptr_t)1;
    CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, 0, fixture.source,
                                         (litryn_source_id){SOURCE_ID + 1}, 1, sizeof(source),
                                         &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_editor_caret_map *)(uintptr_t)1);
    CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, 99, fixture.source,
                                         (litryn_source_id){SOURCE_ID}, 1, sizeof(source),
                                         &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_editor_caret_map *)(uintptr_t)1);
    litryn_source *wrong = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "other", 5, &wrong) == LITRYN_OK);
    CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, 0, wrong,
                                         (litryn_source_id){SOURCE_ID}, 1, 5,
                                         &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT &&
          sentinel == (litryn_editor_caret_map *)(uintptr_t)1);
    litryn_source_destroy(wrong);

    CHECK(litryn_source_create(litryn_allocator_system(), "xxxx", 4, &wrong) == LITRYN_OK);
    const litryn_source_edit history_edit = {0, 1, "y", 1};
    CHECK(litryn_source_apply(wrong, 1, &history_edit, 1) == LITRYN_OK);
    CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, 0, wrong,
                                         (litryn_source_id){SOURCE_ID}, 2, 4,
                                         &sentinel) == LITRYN_ERROR_REVISION_MISMATCH &&
          sentinel == (litryn_editor_caret_map *)(uintptr_t)1);
    litryn_source_destroy(wrong);

    litryn_editor_caret_disposition empty_disposition = LITRYN_EDITOR_CARET_INTERACTIVE;
    litryn_editor_caret_reason empty_reason = LITRYN_EDITOR_CARET_REASON_NONE;
    litryn_authored_edit_caret empty_caret = {{999}, 999, 999, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    CHECK(litryn_editor_caret_empty_block(
              view, 0, fixture.source, (litryn_source_id){SOURCE_ID + 1}, 1, sizeof(source),
              &empty_disposition, &empty_reason, &empty_caret) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(empty_disposition == LITRYN_EDITOR_CARET_INTERACTIVE &&
          empty_reason == LITRYN_EDITOR_CARET_REASON_NONE && empty_caret.position == 999);

    test_allocator_state invalid_baseline = {0};
    litryn_editor_caret_map *invalid_map = NULL;
    CHECK(create_map_with(test_allocator_make(&invalid_baseline), &fixture, view, 0,
                          &invalid_map) == LITRYN_OK);
    litryn_editor_caret_map_destroy(invalid_map);
    CHECK(invalid_baseline.attempts == 1 && invalid_baseline.live_count == 0);
    test_allocator_state invalid_failure = {.fail_on_attempt = 1};
    sentinel = (litryn_editor_caret_map *)(uintptr_t)1;
    CHECK(create_map_with(test_allocator_make(&invalid_failure), &fixture, view, 0, &sentinel) ==
              LITRYN_ERROR_OUT_OF_MEMORY &&
          sentinel == (litryn_editor_caret_map *)(uintptr_t)1 && invalid_failure.live_count == 0 &&
          invalid_failure.allocations == invalid_failure.deallocations);
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return true;
}

static bool compaction_lifetime_and_failures(void)
{
    const char source[] = "caf\xc3\xa9\n";
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, false));
    litryn_editor_view *view = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);

    test_allocator_state baseline = {0};
    litryn_editor_caret_map *map = NULL;
    CHECK(create_map_with(test_allocator_make(&baseline), &fixture, view, 0, &map) == LITRYN_OK);
    const size_t attempts = baseline.attempts;
    litryn_editor_caret_map_destroy(map);
    CHECK(attempts == 2 && baseline.live_count == 0 &&
          baseline.allocations == baseline.deallocations && !baseline.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state state = {0};
        state.fail_on_attempt = fail;
        litryn_editor_caret_map *out = (litryn_editor_caret_map *)(uintptr_t)1;
        CHECK(create_map_with(test_allocator_make(&state), &fixture, view, 0, &out) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              out == (litryn_editor_caret_map *)(uintptr_t)1);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
    }

    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
    CHECK(litryn_source_compact(fixture.source, 1) == LITRYN_OK);
    CHECK(litryn_editor_caret_map_validate_source(map, fixture.source,
                                                  (litryn_source_id){SOURCE_ID}, 1,
                                                  sizeof(source) - 1) == LITRYN_OK);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    const expected_stop expected[] = {
        {0, 0, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        {1, 1, 1, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {2, 2, 2, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {3, 3, 3, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        {5, 4, 5, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
    };
    CHECK(expect_map(map, 0, 0, expected, COUNT(expected)));
    litryn_editor_caret_map_destroy(map);
    return true;
}

static bool fragmented_scalar_compaction(void)
{
    const unsigned char initial[] = {0xc3, 'x', 0xa9, '\n'};
    const litryn_allocator allocator = litryn_allocator_system();
    caret_fixture fixture = {0};
    CHECK(litryn_source_create(allocator, initial, sizeof(initial), &fixture.source) == LITRYN_OK);
    const litryn_source_edit join_scalar = {1, 1, NULL, 0};
    CHECK(litryn_source_apply(fixture.source, 1, &join_scalar, 1) == LITRYN_OK &&
          litryn_source_revision(fixture.source) == 2 && litryn_source_length(fixture.source) == 3);
    CHECK(litryn_token_stream_create(allocator, &fixture.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &fixture.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(fixture.tokens, fixture.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(fixture.syntax, fixture.source, fixture.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(allocator, fixture.source, fixture.syntax,
                                     (litryn_source_id){SOURCE_ID},
                                     &fixture.authored) == LITRYN_OK);
    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(create_map_with(allocator, &fixture, view, 0, &map) == LITRYN_OK);
    CHECK(litryn_editor_caret_map_stop_count(map) == 2);
    litryn_editor_caret_stop before;
    litryn_editor_caret_stop after;
    CHECK(litryn_editor_caret_map_stop(map, 0, &before) == LITRYN_OK &&
          litryn_editor_caret_map_stop(map, 1, &after) == LITRYN_OK);
    CHECK(
        before.display_byte_offset == 0 && before.source.revision == 2 &&
        before.source.position == 0 && before.source.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
        after.display_byte_offset == 2 && after.source.revision == 2 &&
        after.source.position == 2 && after.source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    CHECK(litryn_source_compact(fixture.source, 2) == LITRYN_OK);
    CHECK(litryn_editor_caret_map_validate_source(
              map, fixture.source, (litryn_source_id){SOURCE_ID}, 2, 3) == LITRYN_OK);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    CHECK(litryn_editor_caret_map_stop(map, 1, &after) == LITRYN_OK && after.source.revision == 2 &&
          after.source.position == 2);
    litryn_editor_caret_map_destroy(map);
    return true;
}

static bool first_text(const litryn_authored_result *result, litryn_authored_handle *out_text)
{
    litryn_authored_handle content;
    litryn_authored_handle paragraph;
    const litryn_authored_handle root = litryn_authored_result_root(result);
    CHECK(litryn_authored_result_child(result, root, 0, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_child(result, content, 0, &paragraph) == LITRYN_OK);
    CHECK(litryn_authored_result_child(result, paragraph, 0, out_text) == LITRYN_OK);
    return true;
}

static bool rebuild_after_planned_edit(void)
{
    const char source[] = "Old.\n";
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, sizeof(source) - 1, true));
    litryn_editor_view *old_view = NULL;
    litryn_editor_caret_map *old_map = NULL;
    CHECK(create_view(&fixture, &old_view));
    CHECK(create_map_with(litryn_allocator_system(), &fixture, old_view, 0, &old_map) == LITRYN_OK);

    litryn_editor_caret_stop selection_start;
    litryn_editor_caret_stop selection_end;
    CHECK(litryn_editor_caret_map_stop(old_map, 0, &selection_start) == LITRYN_OK &&
          litryn_editor_caret_map_stop(old_map, 3, &selection_end) == LITRYN_OK);

    litryn_authored_handle text;
    CHECK(first_text(fixture.authored, &text));
    const litryn_authored_text_edit_request request = {
        fixture.source,
        fixture.syntax,
        fixture.authored,
        {SOURCE_ID},
        1,
        sizeof(source) - 1,
        LITRYN_AUTHORED_EDIT_TEXT,
        text,
        {selection_start.source.position,
         selection_end.source.position - selection_start.source.position,
         selection_start.source.affinity, selection_end.source.affinity},
        "New",
        3,
        LITRYN_AUTHORED_EDIT_LINE_LF,
        NULL,
        {0}};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    litryn_text_transition transition;
    CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, fixture.source, &changed) == LITRYN_OK &&
          changed && litryn_source_revision(fixture.source) == 2);
    CHECK(litryn_editor_caret_map_validate_source(
              old_map, fixture.source, (litryn_source_id){SOURCE_ID}, 2, sizeof(source) - 1) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_editor_caret_map *sentinel = (litryn_editor_caret_map *)(uintptr_t)1;
    CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), old_view, 0, fixture.source,
                                         (litryn_source_id){SOURCE_ID}, 2, sizeof(source) - 1,
                                         &sentinel) == LITRYN_ERROR_REVISION_MISMATCH &&
          sentinel == (litryn_editor_caret_map *)(uintptr_t)1);

    CHECK(litryn_token_stream_update(fixture.tokens, fixture.source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(fixture.syntax, fixture.source, fixture.tokens,
                                              &transition, &evidence) == LITRYN_OK);
    litryn_authored_result *next_authored = NULL;
    litryn_authored_sidecar *next_sidecar = NULL;
    CHECK(litryn_authored_update(fixture.authored, fixture.sidecar, fixture.source, fixture.syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                 &next_authored, &next_sidecar, NULL) == LITRYN_OK);
    litryn_syntax_evidence_destroy(evidence);
    litryn_editor_caret_map_destroy(old_map);
    litryn_editor_view_destroy(old_view);
    litryn_authored_result_destroy(fixture.authored);
    litryn_authored_sidecar_destroy(fixture.sidecar);
    fixture.authored = next_authored;
    fixture.sidecar = next_sidecar;

    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
    litryn_editor_caret_stop stop;
    CHECK(litryn_editor_caret_map_stop(map, 3, &stop) == LITRYN_OK && stop.source.revision == 2 &&
          stop.display_byte_offset == 3 && stop.source.position == 3);
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&fixture);
    return true;
}

static bool run_size_case(size_t length, size_t *out_live)
{
    CHECK(length < SIZE_MAX);
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length + 1, 1, (void **)&source) == LITRYN_OK);
    memset(source, 'a', length);
    source[length] = '\n';
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, length + 1, false));
    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) == LITRYN_OK);
    const litryn_editor_caret_measurement measurement = litryn_editor_caret_map_measurement(map);
    CHECK(measurement.source_bytes_inspected == length * 2 && measurement.display_bytes == length &&
          measurement.scalar_stops_emitted == length + 1 && measurement.allocation_calls == 2 &&
          measurement.live_bytes == measurement.allocated_bytes);
    printf("caret run bytes=%zu stops=%zu allocations=%zu allocated=%zu live=%zu\n", length,
           measurement.scalar_stops_emitted, measurement.allocation_calls,
           measurement.allocated_bytes, measurement.live_bytes);
    *out_live = measurement.live_bytes;
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, length + 1, 1);
    return true;
}

static bool document_scale_case(size_t count, size_t *out_map_bytes)
{
    CHECK(count <= SIZE_MAX / 3);
    const size_t length = count * 3;
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&source) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        memcpy(source + i * 3, "x\n\n", 3);
    }
    caret_fixture fixture;
    CHECK(fixture_build(&fixture, source, length, false));
    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    CHECK(create_view(&fixture, &view));
    CHECK(create_map_with(litryn_allocator_system(), &fixture, view, count / 2, &map) == LITRYN_OK);
    const litryn_editor_caret_measurement measurement = litryn_editor_caret_map_measurement(map);
    CHECK(measurement.source_bytes_inspected == 2 && measurement.display_bytes == 1 &&
          measurement.scalar_stops_emitted == 2 && measurement.allocation_calls == 2);
    printf("caret document blocks=%zu selected_source_bytes=%zu stops=%zu map_live=%zu\n", count,
           measurement.source_bytes_inspected, measurement.scalar_stops_emitted,
           measurement.live_bytes);
    *out_map_bytes = measurement.live_bytes;
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    litryn_deallocate(litryn_allocator_system(), source, length, 1);
    return true;
}

static bool scaling(void)
{
    const size_t lengths[] = {32, 4096, 128 * 1024};
    size_t prior = 0;
    for (size_t i = 0; i < COUNT(lengths); ++i)
    {
        size_t live = 0;
        CHECK(run_size_case(lengths[i], &live));
        CHECK(i == 0 || live > prior);
        prior = live;
    }
    const size_t counts[] = {1000, 8000, 32000};
    size_t fixed = 0;
    for (size_t i = 0; i < COUNT(counts); ++i)
    {
        size_t live = 0;
        CHECK(document_scale_case(counts[i], &live));
        if (i == 0)
        {
            fixed = live;
        }
        CHECK(live == fixed);
    }
    return true;
}

static bool negative_control(void)
{
    const char source[] = "abc\n";
    caret_fixture fixture;
    if (!fixture_build(&fixture, source, sizeof(source) - 1, false))
    {
        return false;
    }
    litryn_editor_view *view = NULL;
    litryn_editor_caret_map *map = NULL;
    if (!create_view(&fixture, &view) ||
        create_map_with(litryn_allocator_system(), &fixture, view, 0, &map) != LITRYN_OK)
    {
        litryn_editor_caret_map_destroy(map);
        litryn_editor_view_destroy(view);
        fixture_destroy(&fixture);
        return false;
    }
    litryn_editor_caret_stop stop;
    const bool wrong_position_matched =
        litryn_editor_caret_map_stop(map, 1, &stop) == LITRYN_OK && stop.source.position == 2;
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&fixture);
    return wrong_position_matched;
}

/* Independent test-only boundary enumerator: no production decoder, endpoint
 * predicate, collapsed query or dense caret map participates in this reference. */
static bool reference_literal(const unsigned char *bytes, size_t length, bool *boundaries)
{
    memset(boundaries, 0, (length + 1) * sizeof(*boundaries));
    boundaries[0] = true;
    for (size_t i = 0; i < length;)
    {
        const unsigned char c = bytes[i];
        size_t width;
        unsigned scalar;
        if (c < 0x80)
        {
            width = 1;
            scalar = c;
        }
        else if (c >= 0xc2 && c <= 0xdf)
        {
            width = 2;
            scalar = c & 31u;
        }
        else if (c >= 0xe0 && c <= 0xef)
        {
            width = 3;
            scalar = c & 15u;
        }
        else if (c >= 0xf0 && c <= 0xf4)
        {
            width = 4;
            scalar = c & 7u;
        }
        else
            return false;
        if (width > length - i)
            return false;
        for (size_t j = 1; j < width; ++j)
        {
            if (bytes[i + j] < 0x80 || bytes[i + j] > 0xbf)
                return false;
            scalar = scalar * 64u + (bytes[i + j] & 63u);
        }
        if ((width == 2 && scalar < 0x80) || (width == 3 && scalar < 0x800) ||
            (width == 4 && scalar < 0x10000) || scalar > 0x10ffff ||
            (scalar >= 0xd800 && scalar <= 0xdfff))
            return false;
        i += width;
        boundaries[i] = true;
    }
    return true;
}

typedef struct reference_endpoint
{
    size_t run, position, display;
    litryn_authored_edit_affinity affinity;
} reference_endpoint;

static bool selection_boundaries(const void *source_bytes, size_t length, bool fragmented,
                                 bool require_persistent)
{
    caret_fixture f;
    CHECK(fixture_build(&f, source_bytes, length, true));
    if (fragmented)
    {
        /* Same bytes, several retained pieces, including multibyte scalar seams. */
        for (size_t i = 0; i < length; ++i)
        {
            unsigned char byte = ((const unsigned char *)source_bytes)[i] ^ 1u;
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = &byte, .insert_length = 1};
            CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = (const unsigned char *)source_bytes + i;
            CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) ==
                  LITRYN_OK);
        }
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.authored);
        const litryn_u64 revision = litryn_source_revision(f.source);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, revision) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision) == LITRYN_OK);
        CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                                (litryn_source_id){SOURCE_ID}, &f.authored,
                                                &f.sidecar, NULL) == LITRYN_OK);
    }
    litryn_editor_view *view = NULL;
    CHECK(create_view(&f, &view));
    litryn_editor_view *persistent = NULL;
    const litryn_editor_view_request request = {.source = f.source,
                                                .syntax = f.syntax,
                                                .result = f.authored,
                                                .source_id = {SOURCE_ID},
                                                .expected_revision =
                                                    litryn_source_revision(f.source),
                                                .expected_length = length};
    litryn_editor_view_preparation_measurement preparation;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), view, &request,
                                                &persistent, &preparation) == LITRYN_OK);
    CHECK(!require_persistent || persistent != NULL);
    const litryn_editor_view *views[] = {view, persistent};

    reference_endpoint expected[1024];
    size_t expected_count = 0;
    for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
    {
        litryn_editor_view_run run;
        litryn_editor_view_block block;
        CHECK(litryn_editor_view_run_at(view, i, &run) == LITRYN_OK);
        CHECK(litryn_editor_view_block_at(view, run.block, &block) == LITRYN_OK);
        if (block.kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
            continue;
        const size_t start = run.fragment.origin.start;
        const size_t width = run.fragment.origin.length;
        CHECK(start <= length && width <= length - start && width < 512);
        bool boundaries[512];
        const unsigned char *bytes = (const unsigned char *)source_bytes + start;
        if (run.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            if (!reference_literal(bytes, width, boundaries))
                continue;
            for (size_t j = 0; j <= width; ++j)
            {
                if (!boundaries[j])
                    continue;
                for (size_t side = 0; side < 2; ++side)
                {
                    if ((side == 0 && j == width) || (side == 1 && j == 0))
                        continue;
                    CHECK(expected_count < COUNT(expected));
                    expected[expected_count++] = (reference_endpoint){
                        .run = i,
                        .position = start + j,
                        .display = j,
                        .affinity = side == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                              : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                }
            }
        }
        else if (run.fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                 run.fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION ||
                 run.fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            CHECK(expected_count + 2 <= COUNT(expected));
            expected[expected_count++] =
                (reference_endpoint){.run = i,
                                     .position = start,
                                     .display = 0,
                                     .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
            expected[expected_count++] =
                (reference_endpoint){.run = i,
                                     .position = start + width,
                                     .display = 1,
                                     .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        }
    }
    for (size_t storage = 0; storage < (persistent == NULL ? 1u : 2u); ++storage)
    {
        for (size_t compact = 0; compact < 2; ++compact)
        {
            if (compact != 0)
                CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                      LITRYN_OK);
            for (size_t position = 0; position <= length; ++position)
            {
                for (size_t side = 0; side < 2; ++side)
                {
                    const litryn_authored_edit_caret caret = {
                        .source_id = {SOURCE_ID},
                        .revision = litryn_source_revision(f.source),
                        .position = position,
                        .affinity = side == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                              : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                    const reference_endpoint *reference = NULL;
                    for (size_t i = 0; i < expected_count; ++i)
                        if (expected[i].position == position &&
                            expected[i].affinity == caret.affinity)
                        {
                            CHECK(reference == NULL);
                            reference = &expected[i];
                        }
                    litryn_editor_selection_endpoint endpoint = {.source_length = SIZE_MAX};
                    litryn_editor_caret_location_disposition disposition;
                    litryn_editor_caret_location_reason reason;
                    litryn_editor_caret_location_measurement work;
                    CHECK(litryn_editor_selection_locate_endpoint(
                              views[storage], f.authored, f.source, caret.source_id, caret.revision,
                              length, caret, &disposition, &reason, &endpoint, &work) == LITRYN_OK);
                    CHECK(disposition == (reference == NULL ? LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND
                                                            : LITRYN_EDITOR_CARET_LOCATION_FOUND));
                    if (reference == NULL)
                        CHECK(endpoint.source_length == SIZE_MAX);
                    else
                    {
                        CHECK(endpoint.source.position == position &&
                              endpoint.source.affinity == caret.affinity &&
                              endpoint.target.kind == LITRYN_EDITOR_VISUAL_RUN &&
                              endpoint.target.index == reference->run &&
                              endpoint.target.display_byte_offset == reference->display &&
                              endpoint.view == views[storage] && endpoint.result == f.authored &&
                              endpoint.source_identity == f.source);
                    }
                    CHECK(work.caret_maps_built == 0 && work.query.allocation_calls == 0 &&
                          work.query.queries <= 2);
                }
            }
        }
    }
    litryn_editor_view_destroy(persistent);
    litryn_editor_view_destroy(view);
    fixture_destroy(&f);
    return true;
}

static bool selection_association_and_atomic_range(void)
{
    caret_fixture f;
    caret_fixture other;
    const char *bytes = "Some important text.\n\nTail.\n";
    CHECK(fixture_build(&f, bytes, strlen(bytes), false));
    CHECK(fixture_build(&other, bytes, strlen(bytes), false));
    litryn_editor_view *view = NULL;
    litryn_editor_view *other_view = NULL;
    CHECK(create_view(&f, &view));
    CHECK(create_view(&other, &other_view));
    litryn_authored_edit_post_selection selection = {
        .source_id = {SOURCE_ID},
        .revision = 1,
        .start = 5,
        .length = 9,
        .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    litryn_editor_selection_range mapped;
    litryn_editor_selection_disposition disposition;
    litryn_editor_selection_reason reason;
    CHECK(litryn_editor_selection_map_range(view, f.authored, f.source, strlen(bytes), selection,
                                            &disposition, &reason, &mapped, NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_SELECTION_MAPPED);
    CHECK(mapped.endpoints[0].target.index == 0 &&
          mapped.endpoints[0].target.display_byte_offset == 5 &&
          mapped.endpoints[1].target.index == 0 &&
          mapped.endpoints[1].target.display_byte_offset == 14);
    /* Unchanged old API and dense reference: interior BEFORE_NEXT is not canonical. */
    litryn_editor_visual_target target;
    litryn_editor_caret_location_disposition collapsed;
    litryn_editor_caret_location_reason collapsed_reason;
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), view, f.source,
                                            selection.source_id, 1, strlen(bytes),
                                            mapped.endpoints[0].source, &collapsed,
                                            &collapsed_reason, &target, NULL) == LITRYN_OK &&
          collapsed == LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND);
    litryn_editor_caret_map *dense = NULL;
    CHECK(create_map_with(litryn_allocator_system(), &f, view, 0, &dense) == LITRYN_OK);
    litryn_editor_caret_stop stop;
    CHECK(litryn_editor_caret_map_find_display(dense, 5, &stop) &&
          stop.source.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    litryn_editor_caret_map_destroy(dense);
    for (size_t fault = 0; fault < 8; ++fault)
    {
        litryn_authored_edit_post_selection bad = selection;
        if (fault == 3)
            ++bad.revision;
        if (fault == 4)
            ++bad.source_id.value;
        if (fault == 5)
            bad.length = SIZE_MAX;
        if (fault == 6)
            bad.length = 0;
        if (fault == 7)
            bad.end_affinity = (litryn_authored_edit_affinity)99;
        litryn_editor_selection_range output = {.selection = {.length = SIZE_MAX}};
        litryn_editor_selection_measurement work = {.endpoints = {{.caret_maps_built = SIZE_MAX}}};
        disposition = LITRYN_EDITOR_SELECTION_MAPPED;
        const litryn_result status = litryn_editor_selection_map_range(
            fault == 0 ? other_view : view, fault == 1 ? other.authored : f.authored,
            fault == 2 ? other.source : f.source, strlen(bytes), bad, &disposition, &reason,
            &output, &work);
        CHECK(status ==
              (fault == 3 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(output.selection.length == SIZE_MAX &&
              work.endpoints[0].caret_maps_built == SIZE_MAX &&
              disposition == LITRYN_EDITOR_SELECTION_MAPPED);
    }
    /* Start is representable, end BEFORE_NEXT at a run end is not. */
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_at(view, 0, &run) == LITRYN_OK);
    selection.length = run.fragment.origin.start + run.fragment.origin.length - selection.start;
    selection.end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    litryn_editor_selection_range output = {.selection = {.length = SIZE_MAX}};
    CHECK(litryn_editor_selection_map_range(view, f.authored, f.source, strlen(bytes), selection,
                                            &disposition, &reason, &output, NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_SELECTION_UNSUPPORTED &&
          reason == LITRYN_EDITOR_SELECTION_END && output.selection.length == SIZE_MAX);
    /* Document endpoints map; same-Text commands require their own refinement. */
    selection.length = strlen(bytes) - 1 - selection.start;
    selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    CHECK(litryn_editor_selection_map_range(view, f.authored, f.source, strlen(bytes), selection,
                                            &disposition, &reason, &output, NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_SELECTION_MAPPED && reason == LITRYN_EDITOR_SELECTION_NONE);
    bool same_text;
    litryn_editor_caret_location_measurement extent;
    CHECK(litryn_editor_selection_same_text(&output, &same_text, &extent) == LITRYN_OK &&
          !same_text);
    test_allocator_state allocation = {0};
    litryn_editor_view *allocation_view = NULL;
    const litryn_editor_view_request allocation_request = {.source = f.source,
                                                           .syntax = f.syntax,
                                                           .result = f.authored,
                                                           .source_id = {SOURCE_ID},
                                                           .expected_revision = 1,
                                                           .expected_length = strlen(bytes)};
    CHECK(litryn_editor_view_create(test_allocator_make(&allocation), &allocation_request,
                                    &allocation_view) == LITRYN_OK);
    allocation.fail = true;
    const size_t attempts = allocation.attempts;
    CHECK(litryn_editor_selection_map_range(allocation_view, f.authored, f.source, strlen(bytes),
                                            mapped.selection, &disposition, &reason, &output,
                                            NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_SELECTION_MAPPED && allocation.attempts == attempts);
    litryn_editor_view_destroy(allocation_view);
    CHECK(allocation.live_count == 0 && !allocation.metadata_error);
    /* Mappings own no frontend state, remain intact as immutable metadata. */
    litryn_syntax_tree_destroy(f.syntax);
    f.syntax = NULL;
    litryn_token_stream_destroy(f.tokens);
    f.tokens = NULL;
    selection = mapped.selection;
    CHECK(litryn_editor_selection_map_range(view, f.authored, f.source, strlen(bytes), selection,
                                            &disposition, &reason, &output, NULL) == LITRYN_OK &&
          disposition == LITRYN_EDITOR_SELECTION_MAPPED);
    const litryn_source_edit edit = {.start = 0, .insert = "X", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
    CHECK(litryn_editor_selection_map_range(view, f.authored, f.source, strlen(bytes), selection,
                                            &disposition, &reason, &output,
                                            NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(mapped.endpoints[0].source.revision == 1 && mapped.endpoints[0].source.position == 5);
    litryn_editor_view_destroy(view);
    litryn_editor_view_destroy(other_view);
    fixture_destroy(&f);
    fixture_destroy(&other);
    return true;
}

/* Canonical structure witnesses precede endpoint checks; the view is not the
 * oracle for whether these source spellings contain a comment or math atom. */
static bool selection_construct_boundaries(void)
{
    const struct
    {
        const char *name, *source;
        litryn_syntax_kind syntax_kind;
        size_t count, start, length;
        size_t probe_start, probe_end;
        bool mapped;
    } rows[] = {{"literal mid-line slash prefix", "word // comment\n\nlast\n",
                 LITRYN_SYNTAX_COMMENT, 0, 0, 0, 5, 7, true},
                {"literal backticks and dollars", "word `raw` and $math$\n", LITRYN_SYNTAX_COMMENT,
                 0, 0, 0, 15, 21, true},
                {"line-start prose comment", "word\n-- comment\n\nlast\n", LITRYN_SYNTAX_COMMENT, 1,
                 5, 10, 5, 15, false},
                {"literal padded dollars", "word $ math $ tail\n", LITRYN_SYNTAX_COMMENT, 0, 0, 0,
                 5, 13, true},
                {"literal unpadded dollar endpoints", "word $math$ tail\n", LITRYN_SYNTAX_COMMENT,
                 0, 0, 0, 5, 11, true}};

    for (size_t row = 0; row < COUNT(rows); ++row)
    {
        const size_t length = strlen(rows[row].source);
        caret_fixture f;
        CHECK(fixture_build(&f, rows[row].source, length, false));
        size_t count = 0;
        for (size_t n = 0; n < litryn_syntax_tree_node_count(f.syntax); ++n)
        {
            litryn_syntax_node_info node;
            CHECK(litryn_syntax_tree_node(f.syntax, n, &node) == LITRYN_OK);
            if (node.kind == rows[row].syntax_kind)
            {
                CHECK(node.start == rows[row].start && node.length == rows[row].length &&
                      node.flags == 0);
                ++count;
            }
        }
        CHECK(count == rows[row].count);
        if (rows[row].count == 0)
        {
            bool literal = false;
            for (size_t n = 0; n < litryn_authored_result_node_count(f.authored); ++n)
            {
                litryn_authored_node_info node;
                const litryn_authored_handle handle = {(litryn_u32)n};
                CHECK(litryn_authored_result_node(f.authored, handle, &node) == LITRYN_OK);
                if (node.kind != LITRYN_AUTHORED_TEXT)
                    continue;
                size_t fragments;
                CHECK(litryn_authored_result_text_fragment_count(f.authored, handle, &fragments) ==
                      LITRYN_OK);
                for (size_t j = 0; j < fragments; ++j)
                {
                    litryn_authored_text_fragment fragment;
                    CHECK(litryn_authored_result_text_fragment(f.authored, handle, j, &fragment) ==
                          LITRYN_OK);
                    literal |=
                        fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                        fragment.origin.start <= rows[row].probe_start &&
                        fragment.origin.start + fragment.origin.length >= rows[row].probe_end;
                }
            }
            CHECK(literal);
        }
        litryn_editor_view *view = NULL;
        CHECK(create_view(&f, &view));
        for (size_t position = rows[row].probe_start; position < rows[row].probe_end; ++position)
            for (size_t side = 0; side < 2; ++side)
            {
                litryn_editor_selection_endpoint endpoint = {.source_length = SIZE_MAX};
                litryn_editor_caret_location_disposition disposition;
                litryn_editor_caret_location_reason reason;
                const litryn_authored_edit_caret caret = {
                    .source_id = {SOURCE_ID},
                    .revision = 1,
                    .position = position,
                    .affinity = side == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                          : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                CHECK(litryn_editor_selection_locate_endpoint(
                          view, f.authored, f.source, caret.source_id, 1, length, caret,
                          &disposition, &reason, &endpoint, NULL) == LITRYN_OK);
                CHECK(disposition == (rows[row].mapped ? LITRYN_EDITOR_CARET_LOCATION_FOUND
                                                       : LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND));
                CHECK(rows[row].mapped ? endpoint.source.position == position &&
                                             endpoint.source.affinity == caret.affinity
                                       : endpoint.source_length == SIZE_MAX);
            }
        printf("selection boundary fixture: %s\n", rows[row].name);
        litryn_editor_view_destroy(view);
        fixture_destroy(&f);
    }
    return true;
}

#include "test_text_ranges.h"

static bool selection_tests(void)
{
    CHECK(selection_boundaries("a\\space{}\\space{}b", 18, true, true));
    CHECK(text_fragment_ranges());
    CHECK(interrupted_text_ranges());
    CHECK(selection_construct_boundaries());
    const char *rows[] = {"Some important text.\n",
                          "café á 😀.\n",
                          "a\\*b\nsoft\r\nline\rlast\n",
                          "a\\strong{word}\\emph{next}z\n",
                          "\\document\nSome important text.\n",
                          "\\unknown\n\nword\n",
                          "word // comment\n\nlast\n", /* Literal slash punctuation. */
                          "word `raw` and $math$\n",   /* Unpadded dollars are literal. */
                          "word\n-- comment\n\nlast\n",
                          "word $ math $ tail\n",
                          "\\lua{secret}\n\nword\n",
                          "\\unknown{secret}\n\nword\n",
                          "\\strong{broken\n",
                          "\\paragraph{word}\n",
                          "\\document\n \n",
                          "\\paragraph{}\n",
                          "\\strong{}\n"};
    for (size_t i = 0; i < COUNT(rows); ++i)
        CHECK(selection_boundaries(rows[i], strlen(rows[i]), i < 4, i < 6));
    static const unsigned char invalid[][5] = {{'a', 0xc3, 'b', 'c', 'd'},
                                               {'a', 'b', 'c', 'd', 0xe2},
                                               {'a', 0xed, 0xa0, 0x80, 'b'},
                                               {'a', 0xf4, 0x90, 0x80, 0x80}};
    for (size_t i = 0; i < COUNT(invalid); ++i)
        CHECK(selection_boundaries(invalid[i], sizeof(invalid[i]), true, false));
    CHECK(selection_association_and_atomic_range());
    return true;
}

static bool explicit_space_boundaries(void)
{
    for (size_t reusable = 0; reusable < 2; ++reusable)
    {
        caret_fixture f;
        litryn_editor_view *view = NULL;
        CHECK(fixture_build(&f, "a\\space{}\\space{}b", 18, reusable != 0));
        CHECK(create_view(&f, &view));
        CHECK(litryn_editor_view_run_count(view) == 4);
        unsigned char display[4];
        for (size_t i = 0; i < 4; ++i)
        {
            size_t length;
            CHECK(litryn_editor_view_copy_run_text(view, i, f.source, (litryn_source_id){SOURCE_ID},
                                                   1, 18, display + i, 1, &length,
                                                   NULL) == LITRYN_OK);
            CHECK(length == 1);
        }
        CHECK(memcmp(display, "a  b", 4) == 0);
        /* Independent source 1/9/17 and cumulative display 1/2/3 witness. */
        const expected_stop expected[][2] = {{{0, 0, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                              {1, 1, 9, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}},
                                             {{0, 0, 9, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                              {1, 1, 17, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}}};
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_editor_caret_map *map = NULL;
            CHECK(create_map_with(litryn_allocator_system(), &f, view, i + 1, &map) == LITRYN_OK);
            CHECK(expect_map(map, i + 1, 0, expected[i], 2));
            litryn_editor_caret_map_destroy(map);
        }
        litryn_editor_view_destroy(view);
        fixture_destroy(&f);
    }
    caret_fixture f;
    litryn_editor_view *view = NULL;
    const char *marked = "\\strong{\\emph{\\strong{\\space{}}}}";
    CHECK(fixture_build(&f, marked, strlen(marked), true) && create_view(&f, &view));
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_count(view) == 1 &&
          litryn_editor_view_run_at(view, 0, &run) == LITRYN_OK);
    CHECK(run.fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE &&
          run.fragment.origin.start == 22 && run.fragment.origin.length == 8);
    CHECK(run.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
          run.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE);
    CHECK(run.strong.has_supplier && run.strong.origin.start == 14 &&
          run.strong.origin.length == 17 && run.emphasis.has_supplier &&
          run.emphasis.origin.start == 8 && run.emphasis.origin.length == 24);
    litryn_editor_view_destroy(view);
    fixture_destroy(&f);
    return true;
}

static bool horizontal_normalization(void)
{
    caret_fixture f;
    litryn_editor_view *view = NULL;
    CHECK(fixture_build(&f, "a      b", 8, true));
    CHECK(create_view(&f, &view));
    CHECK(litryn_editor_view_run_count(view) == 3);
    unsigned char display[3];
    for (size_t i = 0; i < 3; ++i)
    {
        size_t length;
        CHECK(litryn_editor_view_copy_run_text(view, i, f.source, (litryn_source_id){SOURCE_ID}, 1,
                                               8, display + i, 1, &length, NULL) == LITRYN_OK &&
              length == 1);
    }
    CHECK(memcmp(display, "a b", 3) == 0);
    const expected_stop stops[] = {{0, 0, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                                   {1, 1, 7, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    litryn_editor_caret_map *map = NULL;
    CHECK(create_map_with(litryn_allocator_system(), &f, view, 1, &map) == LITRYN_OK);
    CHECK(expect_map(map, 1, 0, stops, 2));
    litryn_editor_caret_map_destroy(map);
    litryn_editor_view_destroy(view);
    fixture_destroy(&f);

    static const struct
    {
        const char *source, *display;
        size_t runs;
    } rows[] = {{"a b", "a b", 1},
                {"a\tb", "a b", 3},
                {"a\t \tb", "a b", 3},
                {"a \\space{} b", "a   b", 3},
                {"a  \\space{}  b", "a   b", 5},
                {"a\\space{} b", "a  b", 3},
                {"a \\space{}b", "a  b", 3},
                {"  a  ", "a", 1},

                {"  \n", "", 0},
                {"a  \nb", "a b", 3},
                {"a  \r\nb", "a b", 3},
                {"a  \rb", "a b", 3},
                {"a\xc2\xa0\xc2\xa0"
                 "b",
                 "a\xc2\xa0\xc2\xa0"
                 "b",
                 1},
                {"\\strong{\\emph{\\strong{a\t \tb}}}", "a b", 3},
                {"a  \\!  b", "a ! b", 5}};

    for (size_t r = 0; r < COUNT(rows); ++r)
    {
        CHECK(fixture_build(&f, rows[r].source, strlen(rows[r].source), true));
        view = NULL;
        CHECK(create_view(&f, &view));
        CHECK(litryn_editor_view_run_count(view) == rows[r].runs);
        unsigned char actual[128];
        size_t at = 0;
        for (size_t i = 0; i < rows[r].runs; ++i)
        {
            size_t n;
            CHECK(litryn_editor_view_copy_run_text(view, i, f.source, (litryn_source_id){SOURCE_ID},
                                                   1, strlen(rows[r].source), actual + at,
                                                   sizeof(actual) - at, &n, NULL) == LITRYN_OK);
            at += n;
            litryn_editor_view_run run;
            CHECK(litryn_editor_view_run_at(view, i, &run) == LITRYN_OK);
            if (run.fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
            {
                if (r == 15)
                {
                    CHECK(run.fragment.origin.start == 23 && run.fragment.origin.length == 3 &&
                          run.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
                          run.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
                          run.strong.has_supplier && run.strong.origin.start == 14 &&
                          run.strong.origin.length == 14 && run.emphasis.has_supplier &&
                          run.emphasis.origin.start == 8 && run.emphasis.origin.length == 21);
                }
                CHECK(run.fragment.value == ' ' && !run.fragment.has_secondary_origin &&
                      run.fragment.origin.role == LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT);
                for (size_t offset = 1; offset < run.fragment.origin.length; ++offset)
                {
                    litryn_editor_caret_query_disposition disposition;
                    litryn_editor_caret_reason reason;
                    litryn_editor_caret_candidate candidate = {.display_byte_offset = SIZE_MAX};
                    const litryn_authored_edit_caret caret = {{SOURCE_ID},
                                                              1,
                                                              run.fragment.origin.start + offset,
                                                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
                    CHECK(litryn_editor_caret_query_source(
                              view, i, f.source, (litryn_source_id){SOURCE_ID}, 1,
                              strlen(rows[r].source), caret, &disposition, &reason, &candidate,
                              NULL) == LITRYN_OK &&
                          disposition == LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY &&
                          candidate.display_byte_offset == SIZE_MAX);
                }
            }
        }
        CHECK(at == strlen(rows[r].display) && memcmp(actual, rows[r].display, at) == 0);
        litryn_editor_view_destroy(view);
        fixture_destroy(&f);
    }
    return true;
}

static bool all_tests(void)
{
    printf("Source-linked run-local carets\n");
    CHECK(horizontal_normalization());
    CHECK(explicit_space_boundaries());
    CHECK(selection_tests());
    CHECK(ascii_boundaries());
    CHECK(explicit_document_boundaries());
    CHECK(unicode_scalar_boundaries());
    CHECK(fragment_boundaries());
    CHECK(all_escaped_punctuation());
    CHECK(styled_run_boundaries());
    CHECK(nested_mark_run());
    CHECK(empty_blocks());
    CHECK(invalid_utf8_and_association());
    CHECK(compaction_lifetime_and_failures());
    CHECK(fragmented_scalar_compaction());
    CHECK(rebuild_after_planned_edit());
    CHECK(scaling());
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--selection") == 0)
        return selection_tests() ? EXIT_SUCCESS : EXIT_FAILURE;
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
