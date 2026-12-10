#include "authored_update.h"
#include "editor_caret.h"
#include "editor_view_persistent.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define ID UINT64_C(11116)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

typedef struct fixture
{
    litryn_allocator allocator;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *result;
    litryn_authored_sidecar *sidecar;
    litryn_editor_view *flat;
    litryn_editor_view *tree;
} fixture;

static bool frontend(fixture *f)
{
    const litryn_allocator a =
        litryn_allocator_is_valid(f->allocator) ? f->allocator : litryn_allocator_system();
    const litryn_u64 rev = litryn_source_revision(f->source);
    CHECK(litryn_token_stream_create(a, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, rev) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, rev) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(a, f->source, f->syntax, (litryn_source_id){ID},
                                            &f->result, &f->sidecar, NULL) == LITRYN_OK);
    const litryn_editor_view_request r = {.source = f->source,
                                          .syntax = f->syntax,
                                          .result = f->result,
                                          .source_id = {ID},
                                          .expected_revision = rev,
                                          .expected_length = litryn_source_length(f->source)};
    CHECK(litryn_editor_view_create(a, &r, &f->flat) == LITRYN_OK);
    litryn_editor_view_preparation_measurement m;
    CHECK(litryn_editor_view_prepare_persistent(a, f->flat, &r, &f->tree, &m) == LITRYN_OK);
    CHECK(m.disposition == LITRYN_EDITOR_VIEW_PREPARED ||
          (m.disposition == LITRYN_EDITOR_VIEW_NOT_PREPARED && f->tree == NULL));
    return true;
}

static void destroy_frontend(fixture *f)
{
    litryn_editor_view_destroy(f->tree);
    litryn_editor_view_destroy(f->flat);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->result);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    f->tree = NULL;
    f->flat = NULL;
    f->sidecar = NULL;
    f->result = NULL;
    f->syntax = NULL;
    f->tokens = NULL;
}

static bool make(fixture *f, const void *bytes, size_t length)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &f->source) == LITRYN_OK);
    return frontend(f);
}

static void destroy(fixture *f)
{
    destroy_frontend(f);
    litryn_source_destroy(f->source);
}

static bool equal(litryn_editor_caret_candidate c, litryn_editor_caret_stop s)
{
    return c.run == s.run && c.block == s.block && c.display_byte_offset == s.display_byte_offset &&
           c.source.position == s.source.position && c.source.revision == s.source.revision &&
           c.source.source_id.value == s.source.source_id.value &&
           c.source.affinity == s.source.affinity;
}

/* Slow independent candidate discovery for tests. Linear upper bounds replace
 * production's tree/binary search. Stop mapping uses only the dense API. */
static bool dense_location(const fixture *f, const litryn_editor_view *view,
                           litryn_authored_edit_caret caret,
                           litryn_editor_caret_location_disposition *out_d,
                           litryn_editor_caret_location_reason *out_reason,
                           litryn_editor_visual_target *out_target)
{
    size_t upper = 0;
    const size_t length = litryn_source_length(f->source);
    for (size_t i = 0; i < litryn_editor_view_block_count(view); ++i)
    {
        litryn_editor_view_block b;
        CHECK(litryn_editor_view_block_at(view, i, &b) == LITRYN_OK);
        if (b.whole_origin.start <= caret.position)
            upper = i + 1;
    }
    litryn_editor_caret_location_reason reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NO_BLOCK;
    bool found = false;
    const bool after = caret.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    for (size_t choice = 0; choice < 2 && !found; ++choice)
    {
        const size_t distance = after ? 2 - choice : choice + 1;
        if (upper < distance)
            continue;
        const size_t block_index = upper - distance;
        litryn_editor_view_block b;
        CHECK(litryn_editor_view_block_at(view, block_index, &b) == LITRYN_OK);
        if (caret.position < b.whole_origin.start ||
            caret.position > b.whole_origin.start + b.whole_origin.length)
            continue;
        reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP;
        if (b.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED)
        {
            reason = LITRYN_EDITOR_CARET_LOCATION_REASON_UNSUPPORTED_BLOCK;
            continue;
        }
        if (b.empty)
        {
            litryn_editor_caret_disposition d;
            litryn_editor_caret_reason r;
            litryn_authored_edit_caret empty;
            CHECK(litryn_editor_caret_empty_block(view, block_index, f->source, caret.source_id,
                                                  caret.revision, length, &d, &r,
                                                  &empty) == LITRYN_OK);
            if (d == LITRYN_EDITOR_CARET_INTERACTIVE && empty.position == caret.position &&
                empty.affinity == caret.affinity)
            {
                found = true;
                *out_target = (litryn_editor_visual_target){
                    .kind = LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, .index = block_index};
            }
            continue;
        }
        size_t run_upper = 0;
        for (size_t i = 0; i < b.run_count; ++i)
        {
            litryn_editor_view_run run;
            CHECK(litryn_editor_view_run_at(view, b.first_run + i, &run) == LITRYN_OK);
            if (run.fragment.origin.start <= caret.position)
                run_upper = i + 1;
        }
        for (size_t rc = 0; rc < 2 && !found; ++rc)
        {
            const size_t rd = after ? 2 - rc : rc + 1;
            if (run_upper < rd)
                continue;
            const size_t index = b.first_run + run_upper - rd;
            litryn_editor_view_run run;
            CHECK(litryn_editor_view_run_at(view, index, &run) == LITRYN_OK);
            if (caret.position < run.fragment.origin.start ||
                caret.position > run.fragment.origin.start + run.fragment.origin.length)
                continue;
            litryn_editor_caret_map *map = NULL;
            CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, index, f->source,
                                                 caret.source_id, caret.revision, length,
                                                 &map) == LITRYN_OK);
            if (litryn_editor_caret_map_disposition(map) == LITRYN_EDITOR_CARET_UNSUPPORTED)
                reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NONINTERACTIVE_RUN;
            for (size_t i = 0; i < litryn_editor_caret_map_stop_count(map); ++i)
            {
                litryn_editor_caret_stop stop;
                CHECK(litryn_editor_caret_map_stop(map, i, &stop) == LITRYN_OK);
                if (stop.source.position == caret.position &&
                    stop.source.affinity == caret.affinity)
                {
                    found = true;
                    *out_target = (litryn_editor_visual_target){.kind = LITRYN_EDITOR_VISUAL_RUN,
                                                                .index = index,
                                                                .display_byte_offset =
                                                                    stop.display_byte_offset};
                    break;
                }
            }
            litryn_editor_caret_map_destroy(map);
        }
    }
    *out_d = found ? LITRYN_EDITOR_CARET_LOCATION_FOUND : LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND;
    *out_reason = found ? LITRYN_EDITOR_CARET_LOCATION_REASON_NONE : reason;
    return true;
}

static bool audit(fixture *f, bool global)
{
    const litryn_editor_view *views[] = {f->flat, f->tree};
    const litryn_u64 rev = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    for (size_t v = 0; v < (f->tree != NULL ? COUNT(views) : 1); ++v)
    {
        const litryn_editor_view *view = views[v];
        for (size_t run = 0; run < litryn_editor_view_run_count(view); ++run)
        {
            litryn_editor_caret_map *map = NULL;
            CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), view, run, f->source,
                                                 (litryn_source_id){ID}, rev, length,
                                                 &map) == LITRYN_OK);
            litryn_editor_view_run record;
            CHECK(litryn_editor_view_run_at(view, run, &record) == LITRYN_OK);
            const bool invalid =
                litryn_editor_caret_map_disposition(map) == LITRYN_EDITOR_CARET_UNSUPPORTED;
            for (size_t offset = 0; offset <= record.fragment.origin.length + 1; ++offset)
            {
                litryn_editor_caret_stop stop;
                const bool expected = litryn_editor_caret_map_find_display(map, offset, &stop);
                litryn_editor_caret_candidate candidate = {.run = SIZE_MAX};
                litryn_editor_caret_query_disposition d;
                litryn_editor_caret_reason r;
                litryn_editor_caret_query_measurement m;
                CHECK(litryn_editor_caret_query_display(view, run, f->source,
                                                        (litryn_source_id){ID}, rev, length, offset,
                                                        &d, &r, &candidate, &m) == LITRYN_OK);
                CHECK(d == (invalid    ? LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE
                            : expected ? LITRYN_EDITOR_CARET_QUERY_FOUND
                                       : LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY));
                CHECK(r == litryn_editor_caret_map_reason(map) && m.queries == 1 &&
                      m.allocation_calls == 0 && m.allocated_bytes == 0 &&
                      m.candidates_produced == (expected ? 1u : 0u));
                CHECK(expected ? equal(candidate, stop) : candidate.run == SIZE_MAX);
                if (record.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES && !invalid)
                    CHECK(m.literal_passes == 1 &&
                          m.literal_bytes_inspected == record.fragment.origin.length);
            }
            for (size_t position = 0; position <= length; ++position)
            {
                for (int affinity = 0; affinity < 2; ++affinity)
                {
                    bool expected = false;
                    litryn_editor_caret_stop stop = {0};
                    for (size_t i = 0; i < litryn_editor_caret_map_stop_count(map); ++i)
                    {
                        CHECK(litryn_editor_caret_map_stop(map, i, &stop) == LITRYN_OK);
                        if (stop.source.position == position &&
                            stop.source.affinity == (litryn_authored_edit_affinity)affinity)
                        {
                            expected = true;
                            break;
                        }
                    }
                    const litryn_authored_edit_caret caret = {
                        .source_id = {ID},
                        .revision = rev,
                        .position = position,
                        .affinity = (litryn_authored_edit_affinity)affinity};
                    litryn_editor_caret_candidate candidate = {.run = SIZE_MAX};
                    litryn_editor_caret_query_disposition d;
                    litryn_editor_caret_reason r;
                    CHECK(litryn_editor_caret_query_source(view, run, f->source, caret.source_id,
                                                           rev, length, caret, &d, &r, &candidate,
                                                           NULL) == LITRYN_OK);
                    const bool outside =
                        position < record.fragment.origin.start ||
                        position > record.fragment.origin.start + record.fragment.origin.length;
                    CHECK(d == (!outside && invalid ? LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE
                                : expected          ? LITRYN_EDITOR_CARET_QUERY_FOUND
                                                    : LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY));
                    CHECK(r == (!outside && invalid ? litryn_editor_caret_map_reason(map)
                                                    : LITRYN_EDITOR_CARET_REASON_NONE));
                    CHECK(expected ? equal(candidate, stop) : candidate.run == SIZE_MAX);
                }
            }
            litryn_editor_caret_map_destroy(map);
        }
        if (!global)
            continue;
        for (size_t position = 0; position <= length; ++position)
        {
            for (int affinity = 0; affinity < 2; ++affinity)
            {
                litryn_authored_edit_caret caret = {.source_id = {ID},
                                                    .revision = rev,
                                                    .position = position,
                                                    .affinity =
                                                        (litryn_authored_edit_affinity)affinity};
                litryn_editor_caret_location_disposition d;
                litryn_editor_caret_location_disposition expected_d;
                litryn_editor_caret_location_reason r;
                litryn_editor_caret_location_reason expected_r;
                litryn_editor_visual_target target = {.index = SIZE_MAX};
                litryn_editor_visual_target expected = {.index = SIZE_MAX};
                litryn_editor_caret_location_measurement m;
                CHECK(dense_location(f, view, caret, &expected_d, &expected_r, &expected));
                test_allocator_state failing = {.fail_on_attempt = 1};
                CHECK(litryn_editor_caret_locate_source(test_allocator_make(&failing), view,
                                                        f->source, caret.source_id, rev, length,
                                                        caret, &d, &r, &target, &m) == LITRYN_OK);
                CHECK(d == expected_d && r == expected_r && target.kind == expected.kind &&
                      target.index == expected.index &&
                      target.display_byte_offset == expected.display_byte_offset &&
                      failing.attempts == 0 && m.caret_maps_built == 0 &&
                      m.query.allocation_calls == 0);
            }
        }
    }
    return true;
}

static bool cases(void)
{
    const char *texts[] = {"a\xe2\x82\xacz",
                           "a\xc3\xa9\xce\xbb\xe2\x82\xac\xf0\x9f\x98\x80",
                           "e\xcc\x81",
                           "a\\*b\nc",
                           "a\\*b\rc",
                           "a\\*b\r\nc",
                           "plain \\strong{bold} \\emph{yes} \\strong{no} end",
                           "a\n\n\\paragraph{}\n\nb",
                           "\\document\n\na\\*b\n\\paragraph{}\n ",
                           "a\n\n= heading\n\nb",
                           "a\xff\n\nb",
                           "a\\*\xff",
                           "a\xff\\*b",
                           "a\n\xff"};
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        fixture f;
        CHECK(make(&f, texts[i], strlen(texts[i])));
        CHECK(audit(&f, true));
        if (i < 2)
        {
            const size_t euro[] = {0, 1, 4, 5};
            const size_t mixed[] = {0, 1, 3, 5, 8, 12};
            const size_t *boundaries = i == 0 ? euro : mixed;
            const size_t count = i == 0 ? COUNT(euro) : COUNT(mixed);
            for (size_t b = 0; b < count; ++b)
            {
                litryn_editor_caret_query_disposition d;
                litryn_editor_caret_reason r;
                litryn_editor_caret_candidate c;
                CHECK(litryn_editor_caret_query_display(f.tree, 0, f.source, (litryn_source_id){ID},
                                                        1, strlen(texts[i]), boundaries[b], &d, &r,
                                                        &c, NULL) == LITRYN_OK);
                CHECK(d == LITRYN_EDITOR_CARET_QUERY_FOUND && c.source.position == boundaries[b] &&
                      c.source.affinity == (b == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                   : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
            }
        }
        destroy(&f);
    }
    const unsigned char nul[] = {'a', 0, 'z'};
    fixture f;
    CHECK(make(&f, nul, sizeof(nul)) && audit(&f, true));
    destroy(&f);
    return true;
}

static bool invalid_cases(bool unsound)
{
    const unsigned char tails[][4] = {{0xc0, 0xaf},
                                      {0xe0, 0x80, 0xaf},
                                      {0xf0, 0x80, 0x80, 0xaf},
                                      {0xed, 0xa0, 0x80},
                                      {0xf4, 0x90, 0x80, 0x80},
                                      {0xff},
                                      {0x80},
                                      {0xc3, 'a'},
                                      {0xc3},
                                      {0xe2, 0x82},
                                      {0xf0, 0x9f, 0x98}};
    const size_t lengths[] = {2, 3, 4, 3, 4, 1, 1, 2, 1, 2, 3};
    for (size_t i = 0; i < COUNT(tails); ++i)
    {
        unsigned char bytes[260];
        memset(bytes, 'a', 256);
        memcpy(bytes + 256, tails[i], lengths[i]);
        fixture f;
        CHECK(make(&f, bytes, 256 + lengths[i]));
        const size_t queries[] = {0, 1, 256, 256 + lengths[i], 257 + lengths[i]};
        for (size_t q = 0; q < COUNT(queries); ++q)
        {
            litryn_editor_caret_query_disposition d;
            litryn_editor_caret_reason r;
            litryn_editor_caret_candidate c = {.run = SIZE_MAX};
            CHECK(litryn_editor_caret_query_display(f.tree, 0, f.source, (litryn_source_id){ID}, 1,
                                                    256 + lengths[i], queries[q], &d, &r, &c,
                                                    NULL) == LITRYN_OK);
            if (unsound)
            {
                /* A locally valid prefix is NOT a whole-run proof. Deliberately
                 * wrong test-only observation must fail the hand oracle below. */
                d = LITRYN_EDITOR_CARET_QUERY_FOUND;
                destroy(&f);
                CHECK(d == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE);
            }
            CHECK(d == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE &&
                  r == LITRYN_EDITOR_CARET_REASON_INVALID_UTF8 && c.run == SIZE_MAX);
            if (queries[q] <= 256 + lengths[i])
            {
                const litryn_authored_edit_caret caret = {.source_id = {ID},
                                                          .revision = 1,
                                                          .position = queries[q],
                                                          .affinity =
                                                              LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
                CHECK(litryn_editor_caret_query_source(f.tree, 0, f.source, caret.source_id, 1,
                                                       256 + lengths[i], caret, &d, &r, &c,
                                                       NULL) == LITRYN_OK);
                CHECK(d == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE && c.run == SIZE_MAX);
            }
        }
        destroy(&f);
    }
    return true;
}

static bool associations(void)
{
    fixture f;
    CHECK(make(&f, "abc", 3));
    for (size_t problem = 0; problem < 9; ++problem)
    {
        litryn_editor_caret_query_disposition d = LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
        litryn_editor_caret_reason r = LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY;
        litryn_editor_caret_candidate c = {.run = SIZE_MAX};
        litryn_editor_caret_query_measurement m = {.queries = SIZE_MAX};
        const litryn_result status = litryn_editor_caret_query_display(
            problem == 0 ? NULL : f.tree, problem == 1 ? 999 : 0, problem == 2 ? NULL : f.source,
            (litryn_source_id){problem == 3 ? ID + 1 : ID}, problem == 4 ? 2 : 1,
            problem == 5 ? 4 : 3, 0, problem == 6 ? NULL : &d, problem == 7 ? NULL : &r,
            problem == 8 ? NULL : &c, &m);
        CHECK(status ==
              (problem == 4 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(d == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE &&
              r == LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY && c.run == SIZE_MAX &&
              m.queries == SIZE_MAX);
    }
    for (size_t problem = 0; problem < 4; ++problem)
    {
        litryn_editor_caret_query_disposition d = LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
        litryn_editor_caret_reason r = LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY;
        litryn_editor_caret_candidate c = {.run = SIZE_MAX};
        litryn_editor_caret_query_measurement m = {.queries = SIZE_MAX};
        const litryn_authored_edit_caret caret = {
            .source_id = {problem == 0 ? ID + 1 : ID},
            .revision = problem == 1 ? 2 : 1,
            .position = problem == 2 ? 4 : 0,
            .affinity =
                problem == 3 ? (litryn_authored_edit_affinity)2 : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
        CHECK(litryn_editor_caret_query_source(f.tree, 0, f.source, (litryn_source_id){ID}, 1, 3,
                                               caret, &d, &r, &c, &m) ==
              (problem == 1 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(d == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE &&
              r == LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY && c.run == SIZE_MAX &&
              m.queries == SIZE_MAX);
    }
    fixture other;
    CHECK(make(&other, "abc", 3));
    CHECK(litryn_editor_view_validate_result(f.tree, other.result) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    destroy(&other);
    const litryn_source_edit e = {.start = 1, .insert = "x", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, 1, &e, 1) == LITRYN_OK);
    litryn_editor_caret_query_disposition d = LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
    litryn_editor_caret_reason r = LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY;
    litryn_editor_caret_candidate c = {.run = SIZE_MAX};
    litryn_editor_caret_query_measurement m = {.queries = SIZE_MAX};
    CHECK(litryn_editor_caret_query_display(f.tree, 0, f.source, (litryn_source_id){ID}, 2, 4, 1,
                                            &d, &r, &c, &m) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(c.run == SIZE_MAX && m.queries == SIZE_MAX &&
          r == LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY);
    destroy(&f);
    return true;
}

static bool fragmentation(void)
{
    const unsigned char unit[] = {'a',  0xc3, 0xa9, 0xce, 0xbb, 0xe2,
                                  0x82, 0xac, 0xf0, 0x9f, 0x98, 0x80};
    for (size_t split = 1; split < sizeof(unit); ++split)
    {
        unsigned char bytes[sizeof(unit) + 1];
        memcpy(bytes, unit, split);
        bytes[split] = 'X';
        memcpy(bytes + split + 1, unit + split, sizeof(unit) - split);
        fixture f = {0};
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes), &f.source) ==
              LITRYN_OK);
        const litryn_source_edit e = {.start = split, .delete_length = 1};
        CHECK(litryn_source_apply(f.source, 1, &e, 1) == LITRYN_OK && frontend(&f));
        CHECK(audit(&f, true));
        CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK && audit(&f, true));
        destroy(&f);
    }
    /* A pending four-byte scalar crosses pieces and ends truncated. */
    const unsigned char truncated[] = {'a', 0xf0, 'X', 0x9f, 0x98};
    fixture tail = {0};
    CHECK(litryn_source_create(litryn_allocator_system(), truncated, sizeof(truncated),
                               &tail.source) == LITRYN_OK);
    const litryn_source_edit cut = {.start = 2, .delete_length = 1};
    CHECK(litryn_source_apply(tail.source, 1, &cut, 1) == LITRYN_OK && frontend(&tail));
    CHECK(audit(&tail, true));
    destroy(&tail);
    return true;
}

static bool no_allocations(void)
{
    test_allocator_state state = {0};
    fixture f = {.allocator = test_allocator_make(&state)};
    CHECK(litryn_source_create(f.allocator, "abc", 3, &f.source) == LITRYN_OK && frontend(&f));
    const size_t before = state.attempts;
    state.fail_on_attempt = before + 1;
    litryn_editor_caret_query_disposition d;
    litryn_editor_caret_reason r;
    litryn_editor_caret_candidate c;
    litryn_editor_caret_query_measurement m;
    CHECK(litryn_editor_caret_query_display(f.tree, 0, f.source, (litryn_source_id){ID}, 1, 3, 1,
                                            &d, &r, &c, &m) == LITRYN_OK &&
          d == LITRYN_EDITOR_CARET_QUERY_FOUND);
    CHECK(litryn_editor_caret_query_source(f.flat, 0, f.source, (litryn_source_id){ID}, 1, 3,
                                           c.source, &d, &r, &c, &m) == LITRYN_OK &&
          d == LITRYN_EDITOR_CARET_QUERY_FOUND);
    CHECK(state.attempts == before && m.allocation_calls == 0 && m.allocated_bytes == 0);
    litryn_editor_caret_map *sentinel = NULL;
    CHECK(litryn_editor_caret_map_create(f.allocator, f.tree, 0, f.source, (litryn_source_id){ID},
                                         1, 3, &sentinel) == LITRYN_ERROR_OUT_OF_MEMORY &&
          sentinel == NULL);
    state.fail_on_attempt = 0;
    destroy(&f);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool current_history(void)
{
    fixture f;
    CHECK(make(&f, "abcdef", 6));
    unsigned char expected[206];
    memcpy(expected, "abcdef", 6);
    size_t length = 6;
    for (size_t i = 0; i < 200; ++i)
    {
        const size_t at = i < 100 ? length / 2 : 1 + (i * 37) % (length - 1);
        litryn_editor_caret_query_disposition d;
        litryn_editor_caret_reason r;
        litryn_editor_caret_candidate c;
        CHECK(litryn_editor_caret_query_display(f.tree, 0, f.source, (litryn_source_id){ID}, i + 1,
                                                length, at, &d, &r, &c, NULL) == LITRYN_OK &&
              d == LITRYN_EDITOR_CARET_QUERY_FOUND && c.source.position == at);
        const litryn_source_edit edit = {.start = at, .insert = "X", .insert_length = 1};
        CHECK(litryn_source_apply(f.source, i + 1, &edit, 1) == LITRYN_OK);
        memmove(expected + at + 1, expected + at, length - at);
        expected[at] = 'X';
        ++length;
        CHECK(litryn_source_revision(f.source) == i + 2);
        destroy_frontend(&f);
        CHECK(frontend(&f));
        if (i % 40 == 0)
        {
            CHECK(litryn_source_compact(f.source, i + 2) == LITRYN_OK);
            CHECK(audit(&f, false));
        }
        unsigned char actual[206];
        CHECK(litryn_source_copy(f.source, i + 2, 0, length, actual) == LITRYN_OK &&
              memcmp(actual, expected, length) == 0);
    }
    destroy(&f);
    return true;
}

static bool all(void)
{
    CHECK(cases());
    CHECK(invalid_cases(false));
    CHECK(associations());
    CHECK(fragmentation());
    CHECK(no_allocations());
    CHECK(current_history());
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
        return invalid_cases(true) ? EXIT_SUCCESS : EXIT_FAILURE;
    return argc == 1 && all() ? EXIT_SUCCESS : EXIT_FAILURE;
}
