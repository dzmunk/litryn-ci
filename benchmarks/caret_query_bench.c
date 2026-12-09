/* Production streaming queries versus retained dense construction.
 * Fixture construction and dense/hand oracle checks are outside timing. */
#include "authored_update.h"
#include "editor_caret.h"
#include "editor_view_persistent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SOURCE_ID UINT64_C(11115)
#define SAMPLES 9u
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void require_impl(bool value, int line)
{
    if (!value)
    {
        fprintf(stderr, "caret query experiment failed at line %d\n", line);
        exit(EXIT_FAILURE);
    }
}

#define require(v) require_impl((v), __LINE__)
#define ok(v) require((v) == LITRYN_OK)

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *result;
    litryn_authored_sidecar *sidecar;
    litryn_editor_view *view;
} fixture;

typedef struct query_result
{
    litryn_editor_caret_disposition disposition;
    litryn_editor_caret_reason reason;
    bool found;
    litryn_editor_caret_candidate stop;
    size_t inspected, spans, state_bytes, passes, allocations, requested, candidates;
} query_result;

static litryn_result query(const fixture *f, size_t index, bool source_direction, size_t position,
                           litryn_authored_edit_affinity affinity, query_result *out)
{
    litryn_editor_caret_query_disposition disposition;
    litryn_editor_caret_reason reason;
    litryn_editor_caret_candidate candidate = out->stop;
    litryn_editor_caret_query_measurement m;
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    const litryn_authored_edit_caret caret = {
        .source_id = {SOURCE_ID}, .revision = revision, .position = position, .affinity = affinity};
    const litryn_result status =
        source_direction
            ? litryn_editor_caret_query_source(f->view, index, f->source, caret.source_id, revision,
                                               length, caret, &disposition, &reason, &candidate, &m)
            : litryn_editor_caret_query_display(f->view, index, f->source, caret.source_id,
                                                revision, length, position, &disposition, &reason,
                                                &candidate, &m);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out = (query_result){.disposition = disposition == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE
                                             ? LITRYN_EDITOR_CARET_UNSUPPORTED
                                             : LITRYN_EDITOR_CARET_INTERACTIVE,
                          .reason = reason,
                          .found = disposition == LITRYN_EDITOR_CARET_QUERY_FOUND,
                          .stop = candidate,
                          .inspected = m.literal_bytes_inspected,
                          .spans = m.source_spans_visited,
                          .state_bytes = m.scan_state_bytes,
                          .passes = m.literal_passes,
                          .allocations = m.allocation_calls,
                          .requested = m.allocated_bytes,
                          .candidates = m.candidates_produced};
    return LITRYN_OK;
}

static litryn_editor_caret_candidate from_stop(litryn_editor_caret_stop stop)
{
    return (litryn_editor_caret_candidate){.run = stop.run,
                                           .block = stop.block,
                                           .display_byte_offset = stop.display_byte_offset,
                                           .source = stop.source};
}

static void build_frontend(fixture *f, bool persistent)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_u64 rev = litryn_source_revision(f->source);
    ok(litryn_token_stream_create(a, &f->tokens));
    ok(litryn_syntax_tree_create(a, &f->syntax));
    ok(litryn_token_stream_lex(f->tokens, f->source, rev));
    ok(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, rev));
    ok(litryn_authored_update_initialize(a, f->source, f->syntax, (litryn_source_id){SOURCE_ID},
                                         &f->result, &f->sidecar, NULL));
    const litryn_editor_view_request request = {.source = f->source,
                                                .syntax = f->syntax,
                                                .result = f->result,
                                                .source_id = {SOURCE_ID},
                                                .expected_revision = rev,
                                                .expected_length = litryn_source_length(f->source)};
    ok(litryn_editor_view_create(a, &request, &f->view));
    if (persistent)
    {
        litryn_editor_view *prepared = NULL;
        litryn_editor_view_preparation_measurement m;
        ok(litryn_editor_view_prepare_persistent(a, f->view, &request, &prepared, &m));
        require(m.disposition == LITRYN_EDITOR_VIEW_PREPARED);
        litryn_editor_view_destroy(f->view);
        f->view = prepared;
    }
}

static void destroy_frontend(fixture *f)
{
    litryn_editor_view_destroy(f->view);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->result);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    f->view = NULL;
    f->sidecar = NULL;
    f->result = NULL;
    f->syntax = NULL;
    f->tokens = NULL;
}

static litryn_editor_caret_map *dense(const fixture *f, size_t index)
{
    litryn_editor_caret_map *map = NULL;
    ok(litryn_editor_caret_map_create(
        litryn_allocator_system(), f->view, index, f->source, (litryn_source_id){SOURCE_ID},
        litryn_source_revision(f->source), litryn_source_length(f->source), &map));
    return map;
}

static bool equal_stop(litryn_editor_caret_candidate a, litryn_editor_caret_candidate b)
{
    return a.run == b.run && a.block == b.block && a.display_byte_offset == b.display_byte_offset &&
           a.source.source_id.value == b.source.source_id.value &&
           a.source.revision == b.source.revision && a.source.position == b.source.position &&
           a.source.affinity == b.source.affinity;
}

static void audit_query(const fixture *f, size_t index, const litryn_editor_caret_map *map,
                        size_t offset, bool reverse)
{
    const litryn_editor_caret_stop sentinel = {.run = SIZE_MAX, .block = SIZE_MAX};
    query_result r = {.stop = from_stop(sentinel)};
    ok(query(f, index, false, offset, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &r));
    litryn_editor_caret_stop expected = sentinel;
    const bool found = litryn_editor_caret_map_find_display(map, offset, &expected);
    require(r.disposition == litryn_editor_caret_map_disposition(map) &&
            r.reason == litryn_editor_caret_map_reason(map) && r.found == found &&
            equal_stop(r.stop, from_stop(expected)));
    if (reverse)
    {
        litryn_editor_view_run run;
        ok(litryn_editor_view_run_at(f->view, index, &run));
        /* Literal displacement for misses; exact transformed position for hits. */
        const size_t at = found ? expected.source.position : run.fragment.origin.start + offset;
        for (int affinity = 0; affinity < 2; ++affinity)
        {
            query_result back = {.stop = from_stop(sentinel)};
            if (at > litryn_source_length(f->source))
            {
                require(query(f, index, true, at, (litryn_authored_edit_affinity)affinity, &back) ==
                        LITRYN_ERROR_INVALID_ARGUMENT);
                continue;
            }
            ok(query(f, index, true, at, (litryn_authored_edit_affinity)affinity, &back));
            bool expected_found = false;
            litryn_editor_caret_stop expected_back = sentinel;
            for (size_t i = 0; i < litryn_editor_caret_map_stop_count(map); ++i)
            {
                litryn_editor_caret_stop stop;
                ok(litryn_editor_caret_map_stop(map, i, &stop));
                if (stop.source.position == at &&
                    stop.source.affinity == (litryn_authored_edit_affinity)affinity)
                {
                    expected_found = true;
                    expected_back = stop;
                    break;
                }
            }
            require(back.found == expected_found &&
                    equal_stop(back.stop, from_stop(expected_back)));
            if (at <= litryn_source_length(f->source))
            {
                litryn_editor_caret_location_disposition d;
                litryn_editor_caret_location_reason reason;
                litryn_editor_visual_target target = {.index = SIZE_MAX};
                const litryn_authored_edit_caret caret = {
                    .source_id = {SOURCE_ID},
                    .revision = litryn_source_revision(f->source),
                    .position = at,
                    .affinity = (litryn_authored_edit_affinity)affinity};
                ok(litryn_editor_caret_locate_source(
                    litryn_allocator_system(), f->view, f->source, caret.source_id, caret.revision,
                    litryn_source_length(f->source), caret, &d, &reason, &target, NULL));
                if (back.found)
                {
                    require(d == LITRYN_EDITOR_CARET_LOCATION_FOUND &&
                            reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NONE &&
                            target.kind == LITRYN_EDITOR_VISUAL_RUN && target.index == index &&
                            target.display_byte_offset == back.stop.display_byte_offset);
                }
                else if (litryn_editor_view_run_count(f->view) == 1)
                {
                    require(d == LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND &&
                            target.index == SIZE_MAX);
                    require(reason == (r.disposition == LITRYN_EDITOR_CARET_UNSUPPORTED
                                           ? LITRYN_EDITOR_CARET_LOCATION_REASON_NONINTERACTIVE_RUN
                                           : LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP));
                }
            }
        }
    }
}

static struct timespec now(void)
{
    struct timespec t;
    require(timespec_get(&t, TIME_UTC) == TIME_UTC);
    return t;
}

static double elapsed(struct timespec start)
{
    const struct timespec end = now();
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

static void measure(const char *family, fixture *f, size_t samples)
{
    const size_t bytes = litryn_source_length(f->source);
    require(litryn_editor_view_run_count(f->view) == 1);
    const size_t offsets[] = {0, 1, 2, 3, bytes / 2, bytes - 1, bytes, bytes + 1};
    for (size_t sample = 0; sample <= samples; ++sample)
    {
        struct timespec start = now();
        litryn_editor_caret_map *map = dense(f, 0);
        const double build_ms = elapsed(start);
        const litryn_editor_caret_measurement m = litryn_editor_caret_map_measurement(map);
        for (size_t q = 0; q < COUNT(offsets); ++q)
        {
            const size_t offset = offsets[q];
            query_result r = {0};
            start = now();
            ok(query(f, 0, false, offset, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &r));
            const double stream_ms = elapsed(start);
            litryn_editor_caret_stop stop = {0};
            start = now();
            const bool found = litryn_editor_caret_map_find_display(map, offset, &stop);
            const double dense_ms = elapsed(start);
            query_result back = {0};
            start = now();
            const litryn_result source_status =
                query(f, 0, true, offset, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &back);
            const double source_ms = elapsed(start);
            require(source_status == (offset > bytes ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK));
            require(back.found == (r.found && offset != 0));
            require(found == r.found && (!found || equal_stop(from_stop(stop), r.stop)));
            if (sample == 0)
            {
                audit_query(f, 0, map, offset, true);
            }
            if (sample != 0)
            {
                printf("{\"kind\":\"query\",\"implementation\":\"production\",\"family\":\"%s\","
                       "\"bytes\":%zu,\"sample\":%zu,"
                       "\"offset\":%zu,\"found\":%s,\"reason\":%d,\"inspected\":%zu,\"spans\":%zu,"
                       "\"stream_ms\":%.6f,\"warm_dense_ms\":%.6f,\"source_ms\":%.6f,\"scan_state_"
                       "bytes\":%zu",
                       family, bytes, sample, offset, r.found ? "true" : "false", (int)r.reason,
                       r.inspected, r.spans, stream_ms, dense_ms, source_ms, r.state_bytes);
                printf(",\"passes\":%zu,\"candidates\":%zu,\"allocations\":%zu,"
                       "\"requested\":%zu,\"source_status\":%d}\n",
                       r.passes, r.candidates, r.allocations, r.requested, (int)source_status);
            }
        }
        /* Warm unchanged-run batch: array already built, versus eight fresh scans.
         * The eight query rows above are this batch; no new validity evidence. */
        start = now();
        litryn_editor_caret_map_destroy(map);
        const double destroy_ms = elapsed(start);
        if (sample != 0)
        {
            printf("{\"kind\":\"dense\",\"family\":\"%s\",\"bytes\":%zu,\"sample\":%zu,"
                   "\"build_ms\":%.6f,\"destroy_ms\":%.6f,\"inspected\":%zu,\"stops\":%zu,"
                   "\"allocations\":%zu,\"requested\":%zu,\"live\":%zu}\n",
                   family, bytes, sample, build_ms, destroy_ms, m.source_bytes_inspected,
                   m.scalar_stops_emitted, m.allocation_calls, m.allocated_bytes, m.live_bytes);
        }
    }
}

static void special_cases(void)
{
    const char *forms[] = {"a\\*b\nc", "a\\*b\rc", "a\\*b\r\nc",
                           "e\xcc\x81 \\strong{bold} \\emph{yes} plain"};
    for (size_t form = 0; form < COUNT(forms); ++form)
    {
        fixture f = {0};
        ok(litryn_source_create(litryn_allocator_system(), forms[form], strlen(forms[form]),
                                &f.source));
        build_frontend(&f, form % 2 == 0);
        for (size_t run = 0; run < litryn_editor_view_run_count(f.view); ++run)
        {
            litryn_editor_caret_map *map = dense(&f, run);
            litryn_editor_view_run record;
            ok(litryn_editor_view_run_at(f.view, run, &record));
            for (size_t at = 0; at <= record.fragment.origin.length + 1; ++at)
            {
                audit_query(&f, run, map, at, true);
            }
            if (record.fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
            {
                for (size_t at = 1; at < record.fragment.origin.length; ++at)
                {
                    query_result r = {0};
                    ok(query(&f, run, true, record.fragment.origin.start + at,
                             LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &r));
                    require(!r.found); /* CRLF interior has no stop. */
                }
            }
            litryn_editor_caret_map_destroy(map);
        }
        destroy_frontend(&f);
        litryn_source_destroy(f.source);
    }
    /* Join a scalar across distinct source pieces, then compact at same revision. */
    const unsigned char fragmented[] = {'a', 0xe2, 'X', 0x82, 0xac, 'z'};
    fixture f = {0};
    ok(litryn_source_create(litryn_allocator_system(), fragmented, sizeof(fragmented), &f.source));
    const litryn_source_edit edit = {.start = 2, .delete_length = 1};
    ok(litryn_source_apply(f.source, 1, &edit, 1));
    build_frontend(&f, true);
    for (size_t pass = 0; pass < 2; ++pass)
    {
        litryn_editor_caret_map *map = dense(&f, 0);
        for (size_t at = 0; at <= 6; ++at)
        {
            audit_query(&f, 0, map, at, true);
            query_result r = {0};
            ok(query(&f, 0, false, at, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &r));
            require(r.found == (at == 0 || at == 1 || at == 4 || at == 5));
        }
        litryn_editor_caret_map_destroy(map);
        ok(litryn_source_compact(f.source, 2));
    }
    /* A real edit invalidates old association. No stale candidate is published. */
    const litryn_source_edit insert = {.start = 1, .insert = "b", .insert_length = 1};
    ok(litryn_source_apply(f.source, 2, &insert, 1));
    query_result r = {.stop = {.run = SIZE_MAX}};
    require(query(&f, 0, false, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &r) ==
                LITRYN_ERROR_REVISION_MISMATCH &&
            r.stop.run == SIZE_MAX);
    destroy_frontend(&f);
    build_frontend(&f, true);
    litryn_editor_caret_map *map = dense(&f, 0);
    audit_query(&f, 0, map, 2, true);
    litryn_editor_caret_map_destroy(map);
    destroy_frontend(&f);
    litryn_source_destroy(f.source);
}

int main(int argc, char **argv)
{
    const bool smoke = argc == 2 && strcmp(argv[1], "--smoke") == 0;
    require(argc == 1 || smoke);
    special_cases();
    const size_t sizes[] = {32, 1024, 16384, 131072, 1048576};
    const char *families[] = {"ascii",          "mixed",        "nul",      "invalid_early",
                              "invalid_middle", "invalid_late", "truncated"};
    const unsigned char unit[] = {'a',  0xc3, 0xa9, 0xce, 0xbb, 0xe2,
                                  0x82, 0xac, 0xf0, 0x9f, 0x98, 0x80};
    for (size_t n = 0; n < (smoke ? 2 : COUNT(sizes)); ++n)
    {
        const size_t length = sizes[n];
        unsigned char *bytes = NULL;
        ok(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes));
        for (size_t family = 0; family < COUNT(families); ++family)
        {
            memset(bytes, 'a', length);
            if (family == 1)
            {
                for (size_t i = 0; i + sizeof(unit) <= length; i += sizeof(unit))
                {
                    memcpy(bytes + i, unit, sizeof(unit));
                }
            }
            if (family == 2)
            {
                bytes[length / 2] = 0;
            }
            if (family >= 3 && family <= 5)
            {
                bytes[family == 3 ? 1 : family == 4 ? length / 2 : length - 2] = 0xff;
            }
            if (family == 6)
            {
                bytes[length - 1] = 0xe2;
            }
            fixture f = {0};
            ok(litryn_source_create(litryn_allocator_system(), bytes, length, &f.source));
            build_frontend(&f, true);
            measure(families[family], &f, smoke ? 1 : SAMPLES);
            unsigned char *copy = NULL;
            ok(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&copy));
            ok(litryn_source_copy(f.source, 1, 0, length, copy));
            require(memcmp(bytes, copy, length) == 0);
            litryn_deallocate(litryn_allocator_system(), copy, length, 1);
            if (family == 1)
            {
                const size_t boundaries[] = {0, 1, 3, 5, 8, 12};
                for (size_t i = 0; i < COUNT(boundaries); ++i)
                {
                    query_result r = {0};
                    ok(query(&f, 0, false, boundaries[i], LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &r));
                    require(r.found && r.stop.source.position == boundaries[i]);
                }
            }
            destroy_frontend(&f);
            litryn_source_destroy(f.source);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return EXIT_SUCCESS;
}
