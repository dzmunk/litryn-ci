#include "authored_internal.h"
#include "authored_update.h"
#include "editor_action.h"
#include "editor_caret.h"
#include "editor_view_persistent.h"
#include "source_internal.h"
#include "test_editor_view_check.h"
#include "test_inline_format.h"
#include "test_syntax_check.h"

#include <stdlib.h>

#define SOURCE_ID UINT64_C(11110)

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
    litryn_editor_view *full;
} fixture;

static void destroy(fixture *f)
{
    litryn_editor_view_destroy(f->full);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
    *f = (fixture){0};
}

static litryn_editor_view_request request(const fixture *f)
{
    return (litryn_editor_view_request){.source = f->source,
                                        .syntax = f->syntax,
                                        .result = f->authored,
                                        .source_id = {SOURCE_ID},
                                        .expected_revision = litryn_source_revision(f->source),
                                        .expected_length = litryn_source_length(f->source)};
}

static bool build(fixture *f, const void *bytes, size_t length, bool reuse, bool fragmented)
{
    *f = (fixture){0};
    const litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_source_create(a, bytes, length, &f->source) == LITRYN_OK);
    if (fragmented && length >= 3)
    {
        /* Change/restore separated base bytes into add-buffer bytes. Two
         * appends to an empty source would coalesce and not prove fragmentation. */
        const size_t points[] = {length / 3, length * 2 / 3};
        for (size_t i = 0; i < 2; ++i)
        {
            const unsigned char changed =
                ((const unsigned char *)bytes)[points[i]] ^ (unsigned char)1;
            litryn_source_edit edit = {
                .start = points[i], .delete_length = 1, .insert = &changed, .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = (const unsigned char *)bytes + points[i];
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
        CHECK(litryn_source_tree_piece_count(f->source) >= 3);
    }
    CHECK(litryn_token_stream_create(a, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    if (reuse)
    {
        CHECK(litryn_authored_update_initialize(a, f->source, f->syntax,
                                                (litryn_source_id){SOURCE_ID}, &f->authored,
                                                &f->sidecar, NULL) == LITRYN_OK);
    }
    else
    {
        CHECK(litryn_authored_lower_full(a, f->source, f->syntax, (litryn_source_id){SOURCE_ID},
                                         &f->authored) == LITRYN_OK);
    }
    const litryn_editor_view_request r = request(f);
    CHECK(litryn_editor_view_create(a, &r, &f->full) == LITRYN_OK);
    return true;
}

static bool prepare(const fixture *f, litryn_allocator a, litryn_editor_view **out,
                    litryn_editor_view_preparation_measurement *measurement)
{
    const litryn_editor_view_request r = request(f);
    CHECK(litryn_editor_view_prepare_persistent(a, f->full, &r, out, measurement) == LITRYN_OK);
    if (measurement->disposition != LITRYN_EDITOR_VIEW_PREPARED)
    {
        fprintf(stderr, "not prepared: reason=%d bytes=%zu\n", (int)measurement->reason,
                r.expected_length);
    }
    CHECK(measurement->disposition == LITRYN_EDITOR_VIEW_PREPARED &&
          measurement->reason == LITRYN_EDITOR_VIEW_PREPARATION_NONE);
    CHECK(litryn_editor_view_is_persistent(*out));
    CHECK(litryn_editor_view_persistent_check(*out) == LITRYN_OK);
    CHECK(litryn_editor_view_measure(*out).profile_projections_attempted == 0);
    CHECK(litryn_editor_view_measure(*out).transient_profile_allocation_calls == 0);
    return true;
}

static bool audit_equal(const fixture *f, const litryn_editor_view *prepared)
{
    litryn_editor_view_audit_cursor cursor;
    CHECK(litryn_editor_view_audit_begin(prepared, &cursor) == LITRYN_OK);
    bool available;
    litryn_editor_view_block block;
    for (size_t i = 0; i < litryn_editor_view_block_count(f->full); ++i)
    {
        litryn_editor_view_block expected;
        CHECK(litryn_editor_view_block_at(f->full, i, &expected) == LITRYN_OK);
        CHECK(litryn_editor_view_audit_next(&cursor, &available, &block) == LITRYN_OK && available);
        CHECK(view_blocks_equal(expected, block, f->authored, f->authored));
    }
    CHECK(litryn_editor_view_audit_next(&cursor, &available, &block) == LITRYN_OK && !available);
    CHECK(litryn_editor_view_audit_begin(prepared, &cursor) == LITRYN_OK);
    litryn_editor_view_run run;
    for (size_t i = 0; i < litryn_editor_view_run_count(f->full); ++i)
    {
        litryn_editor_view_run expected;
        CHECK(litryn_editor_view_run_at(f->full, i, &expected) == LITRYN_OK);
        CHECK(litryn_editor_view_audit_next_run(&cursor, &available, &run) == LITRYN_OK &&
              available);
        CHECK(view_runs_equal(expected, run, f->authored, f->authored));
    }
    CHECK(litryn_editor_view_audit_next_run(&cursor, &available, &run) == LITRYN_OK && !available);
    return true;
}

static bool carets_equal(const fixture *f, const litryn_editor_view *prepared, bool exhaustive,
                         size_t current_height)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    for (size_t i = 0; i < litryn_editor_view_run_count(f->full); ++i)
    {
        litryn_editor_caret_map *flat = NULL;
        litryn_editor_caret_map *tree = NULL;
        CHECK(litryn_editor_caret_map_create(a, f->full, i, f->source,
                                             (litryn_source_id){SOURCE_ID}, revision, length,
                                             &flat) == LITRYN_OK);
        CHECK(litryn_editor_caret_map_create(a, prepared, i, f->source,
                                             (litryn_source_id){SOURCE_ID}, revision, length,
                                             &tree) == LITRYN_OK);
        CHECK(litryn_editor_caret_map_disposition(flat) ==
              litryn_editor_caret_map_disposition(tree));
        CHECK(litryn_editor_caret_map_reason(flat) == litryn_editor_caret_map_reason(tree));
        CHECK(litryn_editor_caret_map_stop_count(flat) == litryn_editor_caret_map_stop_count(tree));
        for (size_t s = 0; s < litryn_editor_caret_map_stop_count(flat); ++s)
        {
            litryn_editor_caret_stop x;
            litryn_editor_caret_stop y;
            CHECK(litryn_editor_caret_map_stop(flat, s, &x) == LITRYN_OK);
            CHECK(litryn_editor_caret_map_stop(tree, s, &y) == LITRYN_OK);
            if (s == 0 || s == litryn_editor_caret_map_stop_count(flat) / 2 ||
                s + 1 == litryn_editor_caret_map_stop_count(flat))
            {
                litryn_editor_caret_query_disposition disposition;
                litryn_editor_caret_reason reason;
                litryn_editor_caret_candidate candidate;
                litryn_editor_caret_query_measurement work;
                CHECK(litryn_editor_caret_query_display(prepared, i, f->source,
                                                        (litryn_source_id){SOURCE_ID}, revision,
                                                        length, x.display_byte_offset, &disposition,
                                                        &reason, &candidate, &work) == LITRYN_OK);
                CHECK(disposition == LITRYN_EDITOR_CARET_QUERY_FOUND &&
                      reason == LITRYN_EDITOR_CARET_REASON_NONE && candidate.run == x.run &&
                      candidate.block == x.block &&
                      candidate.display_byte_offset == x.display_byte_offset &&
                      candidate.source.position == x.source.position &&
                      candidate.source.affinity == x.source.affinity && work.allocation_calls == 0);
            }
            CHECK(x.run == y.run && x.block == y.block &&
                  x.display_byte_offset == y.display_byte_offset &&
                  x.scalar_ordinal == y.scalar_ordinal && x.source.position == y.source.position &&
                  x.source.affinity == y.source.affinity &&
                  x.source.revision == y.source.revision &&
                  x.source.source_id.value == y.source.source_id.value);
        }
        litryn_editor_caret_map_destroy(flat);
        litryn_editor_caret_map_destroy(tree);
    }
    for (size_t b = 0; b < litryn_editor_view_block_count(f->full); ++b)
    {
        litryn_editor_caret_disposition fd;
        litryn_editor_caret_disposition pd;
        litryn_editor_caret_reason fr;
        litryn_editor_caret_reason pr;
        litryn_authored_edit_caret fc = {0};
        litryn_authored_edit_caret pc = {0};
        CHECK(litryn_editor_caret_empty_block(f->full, b, f->source, (litryn_source_id){SOURCE_ID},
                                              revision, length, &fd, &fr, &fc) == LITRYN_OK);
        CHECK(litryn_editor_caret_empty_block(prepared, b, f->source, (litryn_source_id){SOURCE_ID},
                                              revision, length, &pd, &pr, &pc) == LITRYN_OK);
        CHECK(fd == pd && fr == pr &&
              (fd != LITRYN_EDITOR_CARET_INTERACTIVE ||
               (fc.position == pc.position && fc.revision == pc.revision &&
                fc.affinity == pc.affinity && fc.source_id.value == pc.source_id.value)));
    }
    for (size_t p = 0; p <= length; p += exhaustive ? 1 : (length / 5 + 1))
    {
        size_t fu;
        size_t pu;
        litryn_editor_view_query_work work;
        CHECK(litryn_editor_view_source_upper_bound(f->full, p, &fu, NULL) == LITRYN_OK);
        CHECK(litryn_editor_view_source_upper_bound(prepared, p, &pu, &work) == LITRYN_OK &&
              fu == pu);
        const litryn_editor_view_preparation_measurement m =
            litryn_editor_view_preparation_measure(prepared);
        /* Preparation cost belongs to a prepared snapshot, not a later local
         * publication. Histories supply their independently audited current height. */
        const size_t height = current_height != 0 ? current_height : m.directory_height;
        CHECK(work.directory_nodes <= height && work.page_owners <= 64);
        for (size_t affinity = 0; affinity < 2; ++affinity)
        {
            const litryn_authored_edit_caret caret = {.source_id = {SOURCE_ID},
                                                      .revision = revision,
                                                      .position = p,
                                                      .affinity =
                                                          (litryn_authored_edit_affinity)affinity};
            litryn_editor_caret_location_disposition fd;
            litryn_editor_caret_location_disposition pd;
            litryn_editor_caret_location_reason fr;
            litryn_editor_caret_location_reason pr;
            litryn_editor_visual_target ft = {0};
            litryn_editor_visual_target pt = {0};
            litryn_editor_caret_location_measurement location_work;
            CHECK(litryn_editor_caret_locate_source(a, f->full, f->source,
                                                    (litryn_source_id){SOURCE_ID}, revision, length,
                                                    caret, &fd, &fr, &ft, NULL) == LITRYN_OK);
            CHECK(litryn_editor_caret_locate_source(
                      a, prepared, f->source, (litryn_source_id){SOURCE_ID}, revision, length,
                      caret, &pd, &pr, &pt, &location_work) == LITRYN_OK);
            CHECK(fd == pd && fr == pr &&
                  (fd != LITRYN_EDITOR_CARET_LOCATION_FOUND ||
                   (ft.kind == pt.kind && ft.index == pt.index &&
                    ft.display_byte_offset == pt.display_byte_offset)));
            CHECK(location_work.directory_nodes_probed <= height &&
                  location_work.page_owners_probed <= 64);
        }
    }
    return true;
}

static bool fixture_classes(void)
{
    const char *sources[] = {"",
                             "Hello.\n\nWorld.\n",
                             "Plain \\strong{bold} and \\emph{em} with \\strike{strike}.\n\n"
                             "\\format(font-weight: 700){outer \\format(font-weight: "
                             "400, italic: true){inner} tail}\n",
                             "a\\*b\\@c\ncontinued.\n",
                             "café 中 λ 😀 e\xcc\x81.\n",
                             "\\paragraph{}\n\\paragraph{\n-- comment\n}\n\\format{}\nAfter.\n",
                             "Before.\n\n\\thing{}\n\nAfter.\n",
                             "Before.\n\n\\document\n\\format{}\n\\thing{}\nAfter.\n",
                             "\\document\n\\format{}\n",
                             "\\document\n\nOne \\strong{bold}.\n\n\\paragraph{}\nTwo.\n \n",
                             ("\xef\xbb\xbf"
                              "One.\r\n\r\nTwo.\rThree.\n")};
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
    {
        fixture f;
        CHECK(build(&f, sources[i], strlen(sources[i]), true, i % 2 != 0));
        test_allocator_state state = {0};
        litryn_editor_view *prepared = NULL;
        litryn_editor_view_preparation_measurement m;
        CHECK(prepare(&f, test_allocator_make(&state), &prepared, &m));
        CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        CHECK(audit_equal(&f, prepared) && carets_equal(&f, prepared, true, 0));
        if (i == 7)
        {
            CHECK(m.owners_enumerated == 5 && m.blocks_consumed == 3 && m.runs_consumed == 2);
        }
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        litryn_editor_view_destroy(f.full);
        f.full = NULL;
        litryn_syntax_tree_destroy(f.syntax);
        f.syntax = NULL;
        litryn_token_stream_destroy(f.tokens);
        f.tokens = NULL;
        CHECK(litryn_editor_view_persistent_check(prepared) == LITRYN_OK);
        for (size_t b = 0; b < litryn_editor_view_block_count(prepared); ++b)
        {
            litryn_editor_view_block block;
            CHECK(litryn_editor_view_block_at(prepared, b, &block) == LITRYN_OK);
            litryn_editor_caret_disposition disposition;
            litryn_editor_caret_reason reason;
            litryn_authored_edit_caret caret = {0};
            CHECK(litryn_editor_caret_empty_block(
                      prepared, b, f.source, (litryn_source_id){SOURCE_ID},
                      litryn_source_revision(f.source), litryn_source_length(f.source),
                      &disposition, &reason, &caret) == LITRYN_OK);
            CHECK(!block.has_empty_insertion ||
                  (caret.position == block.empty_insertion.start &&
                   caret.revision == litryn_source_revision(f.source)));
        }
        for (size_t r = 0; r < litryn_editor_view_run_count(prepared); ++r)
        {
            size_t length;
            CHECK(litryn_editor_view_copy_run_text(
                      prepared, r, f.source, (litryn_source_id){SOURCE_ID},
                      litryn_source_revision(f.source), litryn_source_length(f.source), NULL, 0,
                      &length, NULL) == LITRYN_OK);
            unsigned char *copied = NULL;
            if (length != 0)
            {
                const size_t capacity = length;
                CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&copied) ==
                      LITRYN_OK);
                const litryn_result status = litryn_editor_view_copy_run_text(
                    prepared, r, f.source, (litryn_source_id){SOURCE_ID},
                    litryn_source_revision(f.source), litryn_source_length(f.source), copied,
                    capacity, &length, NULL);
                litryn_deallocate(litryn_allocator_system(), copied, capacity, 1);
                CHECK(status == LITRYN_OK && length == capacity);
            }
            litryn_editor_caret_map *map = NULL;
            CHECK(litryn_editor_caret_map_create(
                      litryn_allocator_system(), prepared, r, f.source,
                      (litryn_source_id){SOURCE_ID}, litryn_source_revision(f.source),
                      litryn_source_length(f.source), &map) == LITRYN_OK);
            if (litryn_editor_caret_map_stop_count(map) != 0)
            {
                litryn_editor_caret_stop stop;
                CHECK(litryn_editor_caret_map_stop(map, litryn_editor_caret_map_stop_count(map) / 2,
                                                   &stop) == LITRYN_OK);
                litryn_editor_caret_location_disposition disposition;
                litryn_editor_caret_location_reason reason;
                litryn_editor_visual_target target;
                CHECK(litryn_editor_caret_locate_source(
                          litryn_allocator_system(), prepared, f.source,
                          (litryn_source_id){SOURCE_ID}, litryn_source_revision(f.source),
                          litryn_source_length(f.source), stop.source, &disposition, &reason,
                          &target, NULL) == LITRYN_OK);
                CHECK(disposition == LITRYN_EDITOR_CARET_LOCATION_FOUND);
            }
            litryn_editor_caret_map_destroy(map);
        }
        litryn_editor_view_destroy(prepared);
        CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
              !state.metadata_error);
        destroy(&f);
    }
    const unsigned char invalid[] = {'a', 0xc0, 0xaf, 0, 0xff, '\n'};
    fixture f;
    CHECK(build(&f, invalid, sizeof(invalid), true, true));
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement m;
    CHECK(prepare(&f, litryn_allocator_system(), &prepared, &m));
    CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(carets_equal(&f, prepared, true, 0));
    litryn_editor_view_destroy(prepared);
    destroy(&f);
    return true;
}

static bool guards_and_locators(void)
{
    const char bytes[] = "One \\strong{bold \\emph{inner}}.\n\n\\paragraph{}\n";
    fixture f;
    fixture other;
    fixture flat;
    CHECK(build(&f, bytes, sizeof(bytes) - 1, true, false));
    CHECK(build(&other, bytes, sizeof(bytes) - 1, true, false));
    CHECK(build(&flat, bytes, sizeof(bytes) - 1, false, false));
    litryn_editor_view_request r = request(&f);
    litryn_editor_view_preparation_measurement m = {.allocated_bytes = 12345};
    litryn_editor_view *out = (litryn_editor_view *)(uintptr_t)1;
    litryn_editor_view_request bad = r;
    ++bad.expected_revision;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.full, &bad, &out,
                                                &m) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(out == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345);
    bad = r;
    ++bad.expected_length;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.full, &bad, &out,
                                                &m) == LITRYN_ERROR_INVALID_ARGUMENT);
    bad = r;
    bad.result = other.authored;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.full, &bad, &out,
                                                &m) == LITRYN_ERROR_INVALID_ARGUMENT);
    r = request(&flat);
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), flat.full, &r, &out,
                                                &m) == LITRYN_OK);
    CHECK(m.disposition == LITRYN_EDITOR_VIEW_NOT_PREPARED &&
          m.reason == LITRYN_EDITOR_VIEW_PREPARATION_FLAT_AUTHORED &&
          out == (litryn_editor_view *)(uintptr_t)1);
    litryn_authored_result *rekeyed = NULL;
    CHECK(litryn_authored_reuse_test_rekey(f.authored, UINT64_C(1) << 28, &rekeyed) == LITRYN_OK);
    for (size_t i = 0; i < litryn_authored_result_node_count(f.authored); ++i)
    {
        const litryn_authored_handle original = {(litryn_u32)i};
        litryn_authored_locator locator;
        CHECK(litryn_authored_locator_from_handle(f.authored, original, &locator) == LITRYN_OK);
        litryn_authored_handle rebound;
        CHECK(litryn_authored_locator_to_handle(f.authored, locator, &rebound) == LITRYN_OK &&
              litryn_authored_handle_equal(original, rebound));
        CHECK(litryn_authored_locator_to_handle(rekeyed, locator, &rebound) == LITRYN_OK &&
              litryn_authored_handle_equal(original, rebound));
        CHECK(litryn_authored_locator_to_handle(other.authored, locator, &rebound) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_locator_to_handle(flat.authored, locator, &rebound) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        locator.token = UINT64_MAX - 1;
        CHECK(litryn_authored_locator_to_handle(f.authored, locator, &rebound) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        locator.token = UINT64_MAX;
        CHECK(litryn_authored_locator_to_handle(f.authored, locator, &rebound) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    litryn_authored_locator loc = {0};
    CHECK(litryn_authored_locator_from_handle(f.authored, litryn_authored_handle_null(), &loc) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_locator_to_handle(f.authored, loc, &(litryn_authored_handle){0}) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_locator_from_handle(flat.authored,
                                              litryn_authored_result_root(flat.authored),
                                              &loc) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_editor_view *prepared = NULL;
    CHECK(prepare(&f, litryn_allocator_system(), &prepared, &m));
    r = request(&f);
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), prepared, &r, &out,
                                                &m) == LITRYN_OK);
    CHECK(m.disposition == LITRYN_EDITOR_VIEW_NOT_PREPARED &&
          m.reason == LITRYN_EDITOR_VIEW_PREPARATION_ALREADY_PREPARED);
    CHECK(litryn_editor_view_validate_result(prepared, other.authored) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    fixture rebased = {.source = f.source, .syntax = f.syntax, .authored = rekeyed};
    const litryn_editor_view_request rebased_request = request(&rebased);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &rebased_request, &rebased.full) ==
          LITRYN_OK);
    litryn_editor_view *rebased_prepared = NULL;
    CHECK(prepare(&rebased, litryn_allocator_system(), &rebased_prepared, &m));
    CHECK(editor_views_equal(rebased.full, rebased_prepared, rekeyed, rekeyed, f.source,
                             (litryn_source_id){SOURCE_ID}));
    litryn_editor_view_destroy(rebased_prepared);
    litryn_editor_view_destroy(rebased.full);
    litryn_authored_result_destroy(rekeyed);
    CHECK(litryn_editor_view_persistent_check(prepared) == LITRYN_OK);
    CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    const litryn_source_edit change = {.start = 0, .insert = "X", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, 1, &change, 1) == LITRYN_OK);
    CHECK(litryn_editor_view_validate_source(prepared, f.source, (litryn_source_id){SOURCE_ID}, 1,
                                             r.expected_length) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_editor_view_block block;
    CHECK(litryn_editor_view_block_at(prepared, 0, &block) == LITRYN_OK);
    litryn_editor_view_destroy(prepared);
    destroy(&flat);
    destroy(&other);
    destroy(&f);
    return true;
}

static bool retired_locator_membership(void)
{
    /* Existing authored LOCAL publication, only to test locator membership.
     * No prepared R+1 EditorView is constructed or published here. */
    fixture f;
    CHECK(build(&f, "One.\n\nTwo.\n", 11, true, false));
    litryn_editor_view_run first;
    litryn_editor_view_run second;
    CHECK(litryn_editor_view_run_at(f.full, 0, &first) == LITRYN_OK);
    CHECK(litryn_editor_view_run_at(f.full, 1, &second) == LITRYN_OK);
    litryn_authored_locator changed;
    litryn_authored_locator unchanged;
    CHECK(litryn_authored_locator_from_handle(f.authored, first.text, &changed) == LITRYN_OK);
    CHECK(litryn_authored_locator_from_handle(f.authored, second.text, &unchanged) == LITRYN_OK);
    const litryn_source_edit edit = {
        .start = 1, .delete_length = 1, .insert = "x", .insert_length = 1};
    const litryn_text_change change = {.old_start = 1, .old_length = 1, .new_length = 1};
    const litryn_text_transition transition = {.old_revision = 1,
                                               .new_revision = 2,
                                               .old_length = 11,
                                               .new_length = 11,
                                               .changes = &change,
                                               .count = 1};
    CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                              &evidence) == LITRYN_OK);
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement m;
    CHECK(litryn_authored_update(f.authored, f.sidecar, f.source, f.syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence, &next,
                                 &sidecar, &m) == LITRYN_OK);
    CHECK(m.reason == LITRYN_AUTHORED_UPDATE_LOCAL);
    litryn_authored_handle rebound;
    CHECK(litryn_authored_locator_to_handle(next, changed, &rebound) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_locator_to_handle(next, unchanged, &rebound) == LITRYN_OK);
    CHECK(litryn_authored_locator_to_handle(f.authored, changed, &rebound) == LITRYN_OK &&
          litryn_authored_handle_equal(rebound, first.text));
    litryn_authored_sidecar_destroy(sidecar);
    litryn_authored_result_destroy(next);
    litryn_syntax_evidence_destroy(evidence);
    destroy(&f);
    return true;
}

static bool failure_sweeps(bool marker)
{
    char source[400];
    for (size_t i = 0; i < 100; ++i)
    {
        memcpy(source + i * 4, "x.\n\n", 4);
    }
    if (marker)
    {
        memcpy(source + 200, "\\blankline{}", 12);
    }
    fixture f;
    CHECK(build(&f, source, sizeof(source), true, false));
    test_allocator_state state = {0};
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement m;
    CHECK(prepare(&f, test_allocator_make(&state), &prepared, &m));
    const size_t attempts = state.attempts;
    const size_t retains = m.retain_calls;
    litryn_editor_view_destroy(prepared);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    const litryn_editor_view_request r = request(&f);
    for (size_t i = 1; i <= attempts; ++i)
    {
        test_allocator_state failure = {.fail_on_attempt = i};
        litryn_editor_view *out = (litryn_editor_view *)(uintptr_t)1;
        litryn_editor_view_preparation_measurement unchanged = {.allocated_bytes = 12345};
        CHECK(litryn_editor_view_prepare_persistent(test_allocator_make(&failure), f.full, &r, &out,
                                                    &unchanged) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(out == (litryn_editor_view *)(uintptr_t)1 && unchanged.allocated_bytes == 12345);
        CHECK(failure.live_count == 0 && failure.allocations == failure.deallocations &&
              !failure.metadata_error);
        CHECK(prepare(&f, test_allocator_make(&failure), &prepared, &m));
        CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        litryn_editor_view_destroy(prepared);
        CHECK(failure.live_count == 0 && failure.allocations == failure.deallocations &&
              !failure.metadata_error);
    }
    for (size_t i = 1; i <= retains; ++i)
    {
        test_allocator_state failure = {0};
        litryn_editor_view *out = (litryn_editor_view *)(uintptr_t)1;
        CHECK(litryn_editor_view_test_prepare_retain(test_allocator_make(&failure), f.full, &r, i,
                                                     &out) == LITRYN_ERROR_LIMIT);
        CHECK(out == (litryn_editor_view *)(uintptr_t)1 && failure.live_count == 0 &&
              failure.allocations == failure.deallocations);
        CHECK(litryn_editor_view_test_prepare_retain(test_allocator_make(&failure), f.full, &r, 0,
                                                     &out) == LITRYN_OK);
        CHECK(litryn_editor_view_persistent_check(out) == LITRYN_OK);
        litryn_editor_view_destroy(out);
        CHECK(failure.live_count == 0 && failure.allocations == failure.deallocations &&
              !failure.metadata_error);
    }
    destroy(&f);
    return true;
}

static bool slices_and_pages(void)
{
    char source[800];
    for (size_t i = 0; i < 200; ++i)
    {
        memcpy(source + i * 4, "x.\n\n", 4);
    }
    fixture f;
    CHECK(build(&f, source, sizeof(source), true, true));
    test_allocator_state state = {0};
    litryn_editor_view *prepared = NULL;
    litryn_editor_view *second = NULL;
    litryn_editor_view_preparation_measurement m;
    CHECK(prepare(&f, test_allocator_make(&state), &prepared, &m));
    CHECK(m.payload_pages == 4 && m.directory_height == 3);
    CHECK(litryn_editor_view_test_retain_limits(prepared) == LITRYN_OK);
    CHECK(litryn_editor_view_test_adjust_width(prepared, true) == LITRYN_OK);
    CHECK(litryn_editor_view_persistent_check(prepared) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_editor_view_test_adjust_width(prepared, false) == LITRYN_OK);
    CHECK(litryn_editor_view_persistent_check(prepared) == LITRYN_OK);
    for (size_t i = 0; i < 200; ++i)
    {
        litryn_editor_view_query_work work;
        CHECK(litryn_editor_view_point_work(prepared, i, true, &work) == LITRYN_OK);
        CHECK(work.directory_nodes <= m.directory_height && work.page_owners <= 7);
    }
    CHECK(prepare(&f, litryn_allocator_system(), &second, &m));
    CHECK(editor_views_equal(prepared, second, f.authored, f.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(audit_equal(&f, prepared) && carets_equal(&f, prepared, false, 0));
    const size_t begins[] = {0, 4, 63, 64, 127, 128, 199};
    const size_t counts[] = {4, 3, 1, 64, 1, 3, 1};
    litryn_editor_view_test_slice *slices[7] = {0};
    for (size_t i = 0; i < 7; ++i)
    {
        CHECK(litryn_editor_view_test_slice_create(prepared, begins[i], counts[i], 7, &slices[i]) ==
              LITRYN_OK);
        litryn_editor_view_slice_info info;
        CHECK(litryn_editor_view_test_slice_check(slices[i], &info) == LITRYN_OK);
        CHECK(info.owners == counts[i] && info.blocks == counts[i] && info.runs == counts[i] &&
              info.first_gap == 7);
        CHECK(info.source_width == 7 + counts[i] * 4 - 1 && info.page_references >= 2);
    }
    litryn_editor_view_test_slice *clone = NULL;
    CHECK(litryn_editor_view_test_slice_clone(slices[1], &clone) == LITRYN_OK);
    for (size_t fail = 1; fail <= 2; ++fail)
    {
        litryn_editor_view_test_slice *out = (litryn_editor_view_test_slice *)(uintptr_t)1;
        litryn_editor_view_test_fail_retain(prepared, fail);
        CHECK(litryn_editor_view_test_slice_clone(clone, &out) == LITRYN_ERROR_LIMIT);
        CHECK(out == (litryn_editor_view_test_slice *)(uintptr_t)1);
    }
    litryn_editor_view_test_fail_retain(prepared, 0);
    litryn_editor_view_slice_info info;
    CHECK(litryn_editor_view_test_slice_check(clone, &info) == LITRYN_OK &&
          info.root_references == 2);
    const size_t allocations = state.attempts;
    for (size_t fail = 1; fail <= 3; ++fail)
    {
        litryn_editor_view_test_slice *out = (litryn_editor_view_test_slice *)(uintptr_t)1;
        litryn_editor_view_test_fail_retain(prepared, fail);
        CHECK(litryn_editor_view_test_slice_create(prepared, 4, 3, 7, &out) == LITRYN_ERROR_LIMIT);
        CHECK(out == (litryn_editor_view_test_slice *)(uintptr_t)1);
    }
    litryn_editor_view_test_fail_retain(prepared, 0);
    for (size_t fail = 1; fail <= 2; ++fail)
    {
        state.fail_on_attempt = state.attempts + fail;
        litryn_editor_view_test_slice *out = (litryn_editor_view_test_slice *)(uintptr_t)1;
        CHECK(litryn_editor_view_test_slice_create(prepared, 4, 3, 7, &out) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(out == (litryn_editor_view_test_slice *)(uintptr_t)1);
        state.fail_on_attempt = 0;
    }
    CHECK(state.attempts > allocations);
    litryn_editor_view_destroy(second);
    litryn_editor_view_destroy(f.full);
    f.full = NULL;
    litryn_editor_view_destroy(prepared);
    for (size_t i = 0; i < 7; ++i)
    {
        CHECK(litryn_editor_view_test_slice_check(slices[i], &info) == LITRYN_OK);
        litryn_editor_view_test_slice_destroy(slices[i]);
    }
    CHECK(litryn_editor_view_test_slice_check(clone, &info) == LITRYN_OK &&
          info.root_references == 1);
    litryn_editor_view_test_slice_destroy(clone);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    destroy(&f);
    return true;
}

static bool zero_owners_at_boundary(void)
{
    char source[512];
    for (size_t i = 0; i < 63; ++i)
    {
        memcpy(source + i * 4, "x.\n\n", 4);
    }
    const char tail[] = "\\document\n\\format{}\n\\thing{}\nlast.\n";
    memcpy(source + 63 * 4, tail, sizeof(tail) - 1);
    fixture f;
    CHECK(build(&f, source, 63 * 4 + sizeof(tail) - 1, true, true));
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement m;
    CHECK(prepare(&f, litryn_allocator_system(), &prepared, &m));
    CHECK(m.owners_enumerated == 67 && m.blocks_consumed == 65 && m.runs_consumed == 64 &&
          m.payload_pages == 2);
    CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(audit_equal(&f, prepared) && carets_equal(&f, prepared, true, 0));
    litryn_editor_view_test_slice *declaration = NULL;
    litryn_editor_view_test_slice *style = NULL;
    CHECK(litryn_editor_view_test_slice_create(prepared, 63, 1, 2, &declaration) == LITRYN_OK);
    CHECK(litryn_editor_view_test_slice_create(prepared, 64, 1, 2, &style) == LITRYN_OK);
    litryn_editor_view_slice_info info;
    CHECK(litryn_editor_view_test_slice_check(declaration, &info) == LITRYN_OK &&
          info.owners == 1 && info.blocks == 0 && info.runs == 0);
    CHECK(litryn_editor_view_test_slice_check(style, &info) == LITRYN_OK && info.owners == 1 &&
          info.blocks == 0 && info.runs == 0);
    litryn_editor_view_test_slice_destroy(declaration);
    litryn_editor_view_test_slice_destroy(style);
    litryn_editor_view_destroy(prepared);
    destroy(&f);
    return true;
}

static bool varied_preparations(void)
{
    /* Repeated full->prepare cases, not R->R+1 persistent publications. */
    for (size_t trial = 1; trial <= 20; ++trial)
    {
        char source[4096];
        size_t length = 0;
        for (size_t i = 0; i < trial * 3; ++i)
        {
            const char *text =
                (i + trial) % 3 == 0 ? "\\strong{b} \\emph{e} \\strike{s} *.\n\n" : "aé 中 😀.\n\n";
            const size_t size = strlen(text);
            CHECK(size <= sizeof(source) - length);
            memcpy(source + length, text, size);
            length += size;
        }
        fixture f;
        CHECK(build(&f, source, length, true, trial % 2 != 0));
        litryn_editor_view *prepared = NULL;
        litryn_editor_view_preparation_measurement m;
        CHECK(prepare(&f, litryn_allocator_system(), &prepared, &m));
        CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        CHECK(audit_equal(&f, prepared));
        litryn_editor_view_destroy(prepared);
        destroy(&f);
    }
    /* One oversized complete owner followed by small owners. */
    char source[1024];
    size_t length = 0;
    for (size_t i = 0; i < 160; ++i)
    {
        memcpy(source + length, "a\\*", 3);
        length += 3;
    }
    memcpy(source + length, "\n\nsmall.\n", 9);
    length += 9;
    fixture f;
    CHECK(build(&f, source, length, true, false));
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement m;
    CHECK(prepare(&f, litryn_allocator_system(), &prepared, &m));
    CHECK(m.payload_pages == 2 && m.runs_consumed > 300);
    CHECK(editor_views_equal(f.full, prepared, f.authored, f.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(audit_equal(&f, prepared));
    litryn_editor_view_destroy(prepared);
    destroy(&f);
    return true;
}

typedef struct publication
{
    litryn_authored_result *result;
    litryn_authored_sidecar *sidecar;
    litryn_authored_presentation_certificate *certificate;
    litryn_authored_edit_caret post;
    litryn_authored_presentation_measurement certificate_work;
    size_t old_children, new_children;
    size_t edit_count;
    litryn_text_change change;
    unsigned char payload[64];
} publication;

static void destroy_publication(publication *p)
{
    litryn_authored_presentation_certificate_destroy(p->certificate);
    litryn_authored_sidecar_destroy(p->sidecar);
    litryn_authored_result_destroy(p->result);
    *p = (publication){0};
}

static bool publish_target_operation(fixture *f, const litryn_editor_view *view,
                                     litryn_editor_visual_target target,
                                     litryn_editor_action_kind kind,
                                     litryn_authored_edit_line_ending ending, const char *literal,
                                     publication *p, test_allocator_state *certificate_failure,
                                     const litryn_editor_visual_range *selected_range)
{
    const litryn_editor_action_request action = {
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .view = view,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f->source),
        .expected_length = litryn_source_length(f->source),
        .target = target,
        .kind = kind,
        .as.insert_literal = {.bytes = literal, .length = strlen(literal)}};
    litryn_editor_action_request command = action;
    if (kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK)
        command.as.paragraph_break = ending;
    litryn_authored_text_edit_plan *edit = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_editor_action_capability capability;
    litryn_authored_edit_capability edit_capability;
    litryn_editor_action_resolution resolution;
    if (selected_range != NULL)
    {
        const litryn_editor_range_action_request range_request = {
            .source = f->source,
            .syntax = f->syntax,
            .result = f->authored,
            .view = view,
            .source_id = {SOURCE_ID},
            .expected_revision = litryn_source_revision(f->source),
            .expected_length = litryn_source_length(f->source),
            .visual = *selected_range,
            .operation = LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION};
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &range_request,
                                                     &edit, &disposition, &edit_capability, &range,
                                                     NULL) == LITRYN_OK);
    }
    else
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &command, &edit,
                                               &disposition, &capability, &edit_capability,
                                               &resolution, NULL) == LITRYN_OK);
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    if (kind == LITRYN_EDITOR_ACTION_INSERT_LITERAL && strcmp(literal, "X") == 0)
    {
        litryn_source_edit patch;
        CHECK(litryn_authored_text_edit_plan_edit_count(edit) == 1 &&
              litryn_authored_text_edit_plan_edit(edit, 0, &patch) == LITRYN_OK &&
              patch.start == resolution.source_caret.position && patch.delete_length == 0 &&
              patch.insert_length == 1 && memcmp(patch.insert, "X", 1) == 0);
    }
    litryn_text_transition transition;
    CHECK(litryn_authored_text_edit_plan_transition(edit, &transition) == LITRYN_OK);
    p->edit_count = transition.count;
    p->change = transition.changes[0];
    litryn_source_edit emitted;
    CHECK(litryn_authored_text_edit_plan_edit(edit, 0, &emitted) == LITRYN_OK);
    if (emitted.insert_length <= sizeof(p->payload) && emitted.insert_length != 0)
        memcpy(p->payload, emitted.insert, emitted.insert_length);
    CHECK(litryn_authored_text_edit_plan_caret(edit, &p->post) == LITRYN_OK);
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(edit, f->source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    litryn_authored_update_measurement authored;
    litryn_authored_update_plan *update = NULL;
    CHECK(litryn_authored_update_plan_create(f->authored, f->sidecar, f->source, f->syntax,
                                             (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                             &update) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_lower(update) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_publish(update, &p->result, &p->sidecar) == LITRYN_OK);
    authored = litryn_authored_update_plan_measure(update);
    if (authored.reason != LITRYN_AUTHORED_UPDATE_LOCAL)
        fprintf(stderr, "authored fallback %d parser_full %d owner %zu\n", authored.reason,
                evidence->full_fallback, evidence->old_owner);
    litryn_authored_presentation_measurement guard;
    litryn_authored_presentation_certificate *not_created =
        (litryn_authored_presentation_certificate *)(uintptr_t)1;
    CHECK(litryn_authored_update_plan_certify_presentation(update, NULL, &not_created, &guard) ==
              LITRYN_OK &&
          guard.disposition == LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED &&
          guard.reason == LITRYN_AUTHORED_PRESENTATION_COMMAND &&
          not_created == (litryn_authored_presentation_certificate *)(uintptr_t)1);
    bool proof = false;
    litryn_authored_paragraph_break_route route = LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE;
    litryn_authored_handle selected = litryn_authored_handle_null();
    litryn_text_transition wrong = transition;
    ++wrong.new_length;
    if (kind == LITRYN_EDITOR_ACTION_INSERT_LITERAL)
    {
        CHECK(litryn_authored_text_edit_plan_literal_proof(
                  edit, f->authored, f->source, &wrong, &proof) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !proof);
        CHECK(litryn_authored_text_edit_plan_paragraph_break_proof(edit, f->authored, f->source,
                                                                   &transition, &route, &selected,
                                                                   NULL, NULL) == LITRYN_OK &&
              route == LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE);
    }
    else if (kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK)
    {
        size_t bytes = 123;
        size_t spans = 456;
        const litryn_authored_paragraph_break_route actual_route =
            litryn_authored_text_edit_plan_measurement(edit).paragraph_break_route;
        for (size_t corrupt = 0; corrupt < 2; ++corrupt)
        {
            CHECK(litryn_authored_text_edit_plan_test_break_facts(
                      edit, corrupt == 0 ? LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE : actual_route,
                      corrupt) == LITRYN_OK);
            guard = (litryn_authored_presentation_measurement){.allocated_bytes = 12345};
            CHECK(litryn_authored_update_plan_certify_presentation(
                      update, edit, &not_created, &guard) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  not_created == (litryn_authored_presentation_certificate *)(uintptr_t)1 &&
                  guard.allocated_bytes == 12345);
        }
        CHECK(litryn_authored_text_edit_plan_test_break_facts(edit, actual_route, 0) == LITRYN_OK);
        CHECK(litryn_authored_text_edit_plan_paragraph_break_proof(
                  edit, p->result, f->source, &transition, &route, &selected, &bytes, &spans) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              route == LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE &&
              !litryn_authored_handle_is_valid(selected) && bytes == 123 && spans == 456);
        CHECK(litryn_authored_text_edit_plan_paragraph_break_proof(
                  edit, f->authored, NULL, &transition, &route, &selected, &bytes, &spans) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              route == LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE && bytes == 123 && spans == 456);
        CHECK(litryn_authored_text_edit_plan_paragraph_break_proof(
                  edit, f->authored, f->source, &wrong, &route, &selected, &bytes, &spans) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              route == LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE && bytes == 123 && spans == 456);
        CHECK(litryn_authored_text_edit_plan_literal_proof(edit, f->authored, f->source,
                                                           &transition, &proof) == LITRYN_OK &&
              !proof);
        CHECK(litryn_authored_text_edit_plan_paragraph_break_proof(edit, f->authored, f->source,
                                                                   &transition, &route, &selected,
                                                                   &bytes, &spans) == LITRYN_OK &&
              bytes != 0 && spans != 0 &&
              route == litryn_authored_text_edit_plan_measurement(edit).paragraph_break_route);
    }

    else
    {
        size_t bytes = 123;
        size_t spans = 456;
        CHECK(litryn_authored_text_edit_plan_deletion_proof(edit, f->authored, f->source, &wrong,
                                                            &proof, &selected, &bytes, &spans) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !proof && bytes == 123 && spans == 456);
        CHECK(litryn_authored_text_edit_plan_deletion_proof(edit, p->result, f->source, &transition,
                                                            &proof, &selected, &bytes, &spans) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !proof && bytes == 123 && spans == 456);
        CHECK(litryn_authored_text_edit_plan_deletion_proof(edit, f->authored, f->source,
                                                            &transition, &proof, &selected, &bytes,
                                                            &spans) == LITRYN_OK &&
              proof);
    }
    if (selected_range != NULL)
    {
        /* All committed payload bytes, including every survivor-shield byte,
         * must match the owned final batch. Invalid finalization fails atomically. */
        for (size_t fault = 0; fault <= emitted.insert_length; ++fault)
        {
            unsigned char *payload = (unsigned char *)emitted.insert;
            if (fault == 0)
                CHECK(litryn_authored_text_edit_plan_test_deletion_finalization(edit, true) ==
                      LITRYN_OK);
            else
                payload[fault - 1] ^= 1;
            guard = (litryn_authored_presentation_measurement){.allocated_bytes = 12345};
            CHECK(litryn_authored_update_plan_certify_presentation(
                      update, edit, &not_created, &guard) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(not_created == (litryn_authored_presentation_certificate *)(uintptr_t)1 &&
                  guard.allocated_bytes == 12345);
            if (fault == 0)
                CHECK(litryn_authored_text_edit_plan_test_deletion_finalization(edit, false) ==
                      LITRYN_OK);
            else
                payload[fault - 1] ^= 1;
        }
    }
    if (certificate_failure != NULL)
    {
        const size_t live = certificate_failure->live_count;
        certificate_failure->fail_on_attempt = certificate_failure->attempts + 1;
        guard = (litryn_authored_presentation_measurement){.allocated_bytes = 12345};
        CHECK(litryn_authored_update_plan_certify_presentation(
                  update, edit, &not_created, &guard) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(not_created == (litryn_authored_presentation_certificate *)(uintptr_t)1 &&
              guard.allocated_bytes == 12345 && certificate_failure->live_count == live);
        certificate_failure->fail_on_attempt = 0;
    }
    CHECK(litryn_authored_update_plan_certify_presentation(update, edit, &p->certificate,
                                                           &p->certificate_work) == LITRYN_OK);
    litryn_authored_update_plan_destroy(update);
    CHECK(authored.reason == LITRYN_AUTHORED_UPDATE_LOCAL && authored.normalized_regions == 1 &&
          authored.full_lower_calls == 0 && authored.reusable_initializations == 0);
    p->old_children = authored.old_children;
    p->new_children = authored.new_children;
    if (p->certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED)
    {
        CHECK(p->certificate_work.owner_queries <=
                  (kind == LITRYN_EDITOR_ACTION_INSERT_LITERAL ? 22u : 35u) &&
              p->certificate_work.body_queries <= 10 && p->certificate_work.locator_queries <= 9u &&
              p->certificate_work.allocation_calls == 1 && p->certificate != NULL);
    }
    else
    {
        CHECK(p->certificate == NULL);
    }
    litryn_authored_text_edit_plan_destroy(edit);
    litryn_syntax_evidence_destroy(evidence);
    return true;
}

static bool publish_target_action(fixture *f, const litryn_editor_view *view,
                                  litryn_editor_visual_target target,
                                  litryn_editor_action_kind kind,
                                  litryn_authored_edit_line_ending ending, const char *literal,
                                  publication *p, test_allocator_state *certificate_failure)
{
    return publish_target_operation(f, view, target, kind, ending, literal, p, certificate_failure,
                                    NULL);
}

static bool publish_action(fixture *f, const litryn_editor_view *view, size_t run, size_t offset,
                           litryn_editor_action_kind kind, litryn_authored_edit_line_ending ending,
                           const char *literal, publication *p, test_allocator_state *failure)
{
    return publish_target_action(
        f, view, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, run, offset}, kind, ending,
        literal, p, failure);
}

static bool publish_literal(fixture *f, const litryn_editor_view *view, size_t run,
                            const char *literal, publication *p,
                            test_allocator_state *certificate_failure)
{
    return publish_action(f, view, run, 1, LITRYN_EDITOR_ACTION_INSERT_LITERAL,
                          LITRYN_AUTHORED_EDIT_LINE_LF, literal, p, certificate_failure);
}

static bool check_relocation(const fixture *current, const litryn_editor_view *view,
                             litryn_authored_edit_caret caret, size_t height)
{
    litryn_editor_caret_location_disposition a;
    litryn_editor_caret_location_disposition b;
    litryn_editor_caret_location_reason ar;
    litryn_editor_caret_location_reason br;
    litryn_editor_visual_target at;
    litryn_editor_visual_target bt;
    litryn_editor_caret_location_measurement work;
    const litryn_u64 revision = litryn_source_revision(current->source);
    const size_t length = litryn_source_length(current->source);
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), current->full,
                                            current->source, (litryn_source_id){SOURCE_ID},
                                            revision, length, caret, &a, &ar, &at,
                                            NULL) == LITRYN_OK);
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), view, current->source,
                                            (litryn_source_id){SOURCE_ID}, revision, length, caret,
                                            &b, &br, &bt, &work) == LITRYN_OK);
    CHECK(a == LITRYN_EDITOR_CARET_LOCATION_FOUND && a == b && ar == br && at.kind == bt.kind &&
          at.index == bt.index && at.display_byte_offset == bt.display_byte_offset &&
          work.directory_nodes_probed <= height && work.page_owners_probed <= 64 &&
          work.caret_maps_built == 0 &&
          work.query.queries == (bt.kind == LITRYN_EDITOR_VISUAL_EMPTY_BLOCK ? 0u : 1u));
    if (bt.kind == LITRYN_EDITOR_VISUAL_RUN)
    {
        litryn_editor_caret_map *map = NULL;
        CHECK(litryn_editor_caret_map_create(litryn_allocator_system(), current->full, bt.index,
                                             current->source, (litryn_source_id){SOURCE_ID},
                                             revision, length, &map) == LITRYN_OK);
        litryn_editor_caret_stop stop;
        CHECK(litryn_editor_caret_map_find_display(map, bt.display_byte_offset, &stop));
        litryn_editor_caret_query_disposition disposition;
        litryn_editor_caret_reason reason;
        litryn_editor_caret_candidate candidate;
        CHECK(litryn_editor_caret_query_source(
                  view, bt.index, current->source, (litryn_source_id){SOURCE_ID}, revision, length,
                  caret, &disposition, &reason, &candidate, NULL) == LITRYN_OK);
        CHECK(disposition == LITRYN_EDITOR_CARET_QUERY_FOUND && candidate.run == stop.run &&
              candidate.block == stop.block &&
              candidate.display_byte_offset == stop.display_byte_offset &&
              candidate.source.source_id.value == stop.source.source_id.value &&
              candidate.source.revision == stop.source.revision &&
              candidate.source.position == stop.source.position &&
              candidate.source.affinity == stop.source.affinity);
        litryn_editor_caret_map_destroy(map);
    }
    return true;
}

static bool incremental_operation_case(size_t count, size_t paragraph, const char *literal,
                                       bool rich, litryn_editor_action_kind kind)
{
    char *source = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), count * 64 + 128, 1, (void **)&source) ==
          LITRYN_OK);
    size_t length = 0;
    size_t run = 0;
    size_t insertion = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const char *text = rich && i != paragraph && i % 11 == 0
                               ? "\\strong{b} \\emph{e} \\strike{s} a*.\n\n"
                               : "abc.\n\n";
        if (i == paragraph)
        {
            insertion = length + 1;
        }
        memcpy(source + length, text, strlen(text));
        length += strlen(text);
    }
    if (rich)
    {
        const char tail[] = "\\document\n\\format{}\n\\thing{}\nlast.\n";
        memcpy(source + length, tail, sizeof(tail) - 1);
        length += sizeof(tail) - 1;
    }
    fixture f;
    CHECK(build(&f, source, length, true, rich));
    litryn_editor_view_block changed;
    CHECK(litryn_editor_view_block_at(f.full, paragraph, &changed) == LITRYN_OK);
    run = changed.first_run;
    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    litryn_editor_view_preparation_measurement preparation;
    CHECK(prepare(&f, litryn_allocator_system(), &old, &preparation));
    litryn_editor_view_run old_run;
    CHECK(litryn_editor_view_run_at(old, run, &old_run) == LITRYN_OK);
    litryn_authored_locator old_text;
    CHECK(litryn_authored_locator_from_handle(f.authored, old_run.text, &old_text) == LITRYN_OK);
    publication p = {0};
    const bool deletion =
        kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD || kind == LITRYN_EDITOR_ACTION_DELETE_FORWARD;
    CHECK(publish_action(&f, old, run, kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD ? 2 : 1, kind,
                         LITRYN_AUTHORED_EDIT_LINE_LF, literal, &p, NULL));
    const char *spelling = strcmp(literal, "{") == 0 ? "\\{" : literal;
    const size_t added = deletion ? 0 : strlen(spelling);
    const size_t removed = deletion ? 1 : 0;
    const size_t new_length = length + added - removed;
    char *exact = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length + added, 1, (void **)&exact) ==
          LITRYN_OK);
    memcpy(exact, source, insertion);
    memcpy(exact + insertion, spelling, added);
    memcpy(exact + insertion + added, source + insertion + removed, length - insertion - removed);
    char *actual = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), length + added, 1, (void **)&actual) ==
          LITRYN_OK);
    CHECK(litryn_source_length(f.source) == new_length);
    CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), 0, new_length, actual) ==
              LITRYN_OK &&
          memcmp(actual, exact, new_length) == 0);
    if (deletion)
    {
        CHECK(p.post.position == insertion &&
              p.post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    }
    litryn_deallocate(litryn_allocator_system(), actual, length + added, 1);
    litryn_deallocate(litryn_allocator_system(), exact, length + added, 1);
    fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
    const litryn_editor_view_request r = request(&current);
    litryn_editor_view_update_measurement m;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r, p.certificate,
                                               &next, &m) == LITRYN_OK);
    CHECK(m.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && m.owners_rebuilt == 1 &&
          m.profile_projections_attempted == 1 && m.payload_pages_allocated == 1 &&
          m.directory_nodes_visited < 16 * (preparation.directory_height + 1) &&
          m.allocation_calls < 16 * (preparation.directory_height + 1));
    litryn_authored_handle retired;
    CHECK(litryn_authored_locator_to_handle(p.result, old_text, &retired) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_editor_view_sharing_audit sharing;
    CHECK(litryn_editor_view_test_sharing(old, next, &sharing) == LITRYN_OK &&
          sharing.shared_owners == preparation.owners_enumerated - 1 &&
          sharing.shared_page_descriptors == m.shared_page_descriptors &&
          sharing.height <= preparation.directory_height + 2);
    if (count >= 1000)
    {
        CHECK(sharing.shared_directory_nodes > 10);
    }
    /* Certificate and donor are unnecessary after publication. No exhaustive
     * audit or full oracle is part of the production update above. */
    litryn_authored_presentation_certificate_destroy(p.certificate);
    p.certificate = NULL;
    litryn_editor_view_destroy(f.full);
    f.full = NULL;
    CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) == LITRYN_OK);
    CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(audit_equal(&current, next));
    CHECK(check_relocation(&current, next, p.post, sharing.height));
    if (count == 200 && paragraph == 1)
    {
        CHECK(litryn_source_compact(f.source, r.expected_revision) == LITRYN_OK);
        CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
    }
    CHECK(litryn_editor_view_validate_source(old, f.source, (litryn_source_id){SOURCE_ID},
                                             r.expected_revision,
                                             r.expected_length) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_editor_view_block_at(old, paragraph, &changed) == LITRYN_OK);
    if (paragraph % 2 == 0)
    {
        litryn_editor_view_destroy(old);
        old = NULL;
        destroy(&f);
        /* current source was just destroyed; metadata still needs only R+1. */
        CHECK(litryn_editor_view_block_at(next, count - 1, &changed) == LITRYN_OK);
    }
    litryn_editor_view_destroy(current.full);
    litryn_editor_view_destroy(next);
    destroy_publication(&p);
    if (old != NULL)
    {
        CHECK(litryn_editor_view_block_at(old, paragraph, &changed) == LITRYN_OK);
        CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK);
        litryn_editor_view_destroy(old);
        destroy(&f);
    }
    litryn_deallocate(litryn_allocator_system(), source, count * 64 + 128, 1);
    return true;
}

static bool independent_publication_oracle(const fixture *current, const litryn_editor_view *view,
                                           litryn_authored_edit_caret post, size_t height)
{
    fixture cold = {.source = current->source};
    const litryn_allocator a = litryn_allocator_system();
    const litryn_u64 revision = litryn_source_revision(cold.source);
    CHECK(litryn_token_stream_create(a, &cold.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &cold.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(cold.tokens, cold.source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(cold.syntax, cold.source, cold.tokens, revision) == LITRYN_OK);
    CHECK(test_syntax_equal(current->syntax, cold.syntax));
    if (current->tokens != NULL)
    {
        CHECK(litryn_token_stream_count(current->tokens) == litryn_token_stream_count(cold.tokens));
        for (size_t i = 0; i < litryn_token_stream_count(cold.tokens); ++i)
        {
            litryn_token x;
            litryn_token y;
            CHECK(litryn_token_stream_get(current->tokens, i, &x) == LITRYN_OK &&
                  litryn_token_stream_get(cold.tokens, i, &y) == LITRYN_OK);
            CHECK(x.kind == y.kind && x.punctuation == y.punctuation && x.start == y.start &&
                  x.length == y.length);
        }
    }
    CHECK(litryn_authored_lower_full(a, cold.source, cold.syntax, (litryn_source_id){SOURCE_ID},
                                     &cold.authored) == LITRYN_OK);
    bool equal = false;
    CHECK(litryn_authored_result_equal(current->authored, cold.authored, &equal) == LITRYN_OK &&
          equal);
    const litryn_editor_view_request r = request(&cold);
    CHECK(litryn_editor_view_create(a, &r, &cold.full) == LITRYN_OK);
    CHECK(editor_views_equal(cold.full, view, cold.authored, current->authored, cold.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(check_relocation(&cold, view, post, height));
    cold.source = NULL;
    destroy(&cold);
    return true;
}

static bool incremental_case(size_t count, size_t paragraph, const char *literal, bool rich)
{
    return incremental_operation_case(count, paragraph, literal, rich,
                                      LITRYN_EDITOR_ACTION_INSERT_LITERAL);
}

static bool ordinary_edge_publication(fixture *f, litryn_editor_view *old,
                                      litryn_editor_view_block block, size_t offset,
                                      litryn_authored_edit_line_ending ending, const char *expected)
{
    const litryn_editor_action_request command = {
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .view = old,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f->source),
        .expected_length = litryn_source_length(f->source),
        .target = {LITRYN_EDITOR_VISUAL_RUN, block.first_run, offset},
        .kind = LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK,
        .as.paragraph_break = ending};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_editor_action_capability capability;
    litryn_authored_edit_capability edit_capability;
    litryn_editor_action_resolution resolution;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &command, &plan, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    if (disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        litryn_editor_view_run run;
        litryn_editor_view_block neighbor;
        CHECK(expected == NULL && plan == NULL &&
              edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY);
        CHECK(litryn_editor_view_run_at(old, block.first_run, &run) == LITRYN_OK &&
              litryn_editor_view_block_at(old, run.block + 1, &neighbor) == LITRYN_OK &&
              neighbor.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED &&
              litryn_source_revision(f->source) == command.expected_revision);
        return true;
    }
    CHECK(plan != NULL && capability == LITRYN_EDITOR_ACTION_CAPABLE);
    litryn_authored_edit_post_selection post;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
    fixture current = {.source = f->source, .syntax = f->syntax, .authored = f->authored};
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_editor_view *next = NULL;
    if (disposition == LITRYN_AUTHORED_EDIT_PREPARED)
    {
        litryn_text_transition transition;
        CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f->source, &changed) == LITRYN_OK &&
              changed);
        CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_update_plan *update = NULL;
        CHECK(litryn_authored_update_plan_create(f->authored, f->sidecar, f->source, f->syntax,
                                                 (litryn_source_id){SOURCE_ID}, &transition,
                                                 evidence, &update) == LITRYN_OK);
        CHECK(litryn_authored_update_plan_lower(update) == LITRYN_OK);
        CHECK(litryn_authored_update_plan_publish(update, &result, &sidecar) == LITRYN_OK);
        litryn_authored_presentation_certificate *certificate = NULL;
        litryn_authored_presentation_measurement measurement;
        CHECK(litryn_authored_update_plan_certify_presentation(update, plan, &certificate,
                                                               &measurement) == LITRYN_OK &&
              certificate == NULL &&
              measurement.disposition == LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED);
        litryn_authored_update_plan_destroy(update);
        litryn_syntax_evidence_destroy(evidence);
        current.authored = result;
    }
    else
    {
        CHECK(disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              post.revision == command.expected_revision &&
              post.kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START);
    }
    litryn_editor_view_request r = request(&current);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) == LITRYN_OK);
    litryn_editor_view_preparation_measurement preparation;
    CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), current.full, &r, &next,
                                                &preparation) == LITRYN_OK &&
          preparation.disposition == LITRYN_EDITOR_VIEW_PREPARED);
    CHECK(editor_views_equal(current.full, next, current.authored, current.authored, f->source,
                             (litryn_source_id){SOURCE_ID}));
    if (expected != NULL)
    {
        size_t n = strlen(expected);
        char *bytes = NULL;
        CHECK(litryn_source_length(f->source) == n);
        CHECK(litryn_allocate(litryn_allocator_system(), n, 1, (void **)&bytes) == LITRYN_OK);
        CHECK(litryn_source_copy(f->source, post.revision, 0, n, bytes) == LITRYN_OK &&
              memcmp(bytes, expected, n) == 0);
        litryn_deallocate(litryn_allocator_system(), bytes, n, 1);
    }
    litryn_authored_edit_caret witness = {post.source_id, post.revision, post.start,
                                          post.start_affinity};
    if (post.kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START)
    {
        litryn_authored_text_edit_request q = {.source = f->source,
                                               .syntax = f->syntax,
                                               .result = current.authored,
                                               .source_id = {SOURCE_ID},
                                               .expected_revision = post.revision,
                                               .expected_length = r.expected_length};
        litryn_authored_paragraph_gap gap;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_paragraph_gap_query(&q, true, post.start, &gap, &edit_capability,
                                                  &work) == LITRYN_OK &&
              edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE && gap.position == post.start);
        witness = resolution.source_caret;
        witness.revision = post.revision;
    }
    CHECK(independent_publication_oracle(&current, next, witness, preparation.directory_height));
    CHECK(litryn_source_compact(f->source, post.revision) == LITRYN_OK);
    CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK &&
          litryn_editor_view_persistent_check(next) == LITRYN_OK);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(current.full);
    litryn_authored_sidecar_destroy(sidecar);
    litryn_authored_result_destroy(result);
    return true;
}

static bool break_case(const void *bytes, size_t length, size_t paragraph, size_t offset,
                       litryn_authored_paragraph_break_route route,
                       litryn_authored_edit_line_ending ending, const char *expected)
{
    fixture f;
    CHECK(build(&f, bytes, length, true, true));
    const litryn_u64 revision = litryn_source_revision(f.source);
    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, litryn_allocator_system(), &old, &prep));
    litryn_editor_view_block block;
    CHECK(litryn_editor_view_block_at(old, paragraph, &block) == LITRYN_OK);
    if (block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH &&
        route != LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE)
    {
        CHECK(ordinary_edge_publication(&f, old, block, offset, ending, expected));
        litryn_editor_view_destroy(old);
        destroy(&f);
        return true;
    }
    if (length == 200 * 9)
        CHECK(prep.payload_pages == 4);
    publication p = {0};
    const bool published = publish_target_action(
        &f, old,
        (litryn_editor_visual_target){block.empty ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                  : LITRYN_EDITOR_VISUAL_RUN,
                                      block.empty ? paragraph : block.first_run, offset},
        LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, ending, "", &p, NULL);
    if (!published)
        fprintf(stderr, "break publication: route=%d source=%.*s\n", (int)route, (int)length,
                (const char *)bytes);
    CHECK(published);
    if (p.certificate == NULL)
        fprintf(stderr,
                "break uncertified: reason=%d old=%zu new=%zu paragraph=%zu route=%d source=%.*s\n",
                (int)p.certificate_work.reason, p.old_children, p.new_children, paragraph,
                (int)route, (int)length, (const char *)bytes);
    CHECK(((p.old_children == 1 && p.new_children == 2) ||
           (p.old_children == 0 && p.new_children == 1)) &&
          p.certificate != NULL);
    litryn_authored_presentation_facts facts;
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, f.authored, p.result,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_OK);
    CHECK(facts.operation == LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_BREAK && facts.route == route &&
          facts.new_count == 2);
    if (expected != NULL)
    {
        const size_t n = strlen(expected);
        char *actual = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), n, 1, (void **)&actual) == LITRYN_OK);
        CHECK(litryn_source_length(f.source) == n &&
              litryn_source_copy(f.source, revision + 1, 0, n, actual) == LITRYN_OK &&
              memcmp(actual, expected, n) == 0);
        litryn_deallocate(litryn_allocator_system(), actual, n, 1);
    }
    fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
    const litryn_editor_view_request r = request(&current);
    litryn_editor_view_update_measurement m;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r, p.certificate,
                                               &next, &m) == LITRYN_OK);
    CHECK(m.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && m.owners_replaced == 1 &&
          m.owners_rebuilt == 2 && m.blocks_rebuilt == 2 && m.profile_projections_attempted == 2 &&
          m.payload_pages_allocated == 1 && m.owners_shared == prep.owners_enumerated - 1 &&
          m.directory_nodes_visited < 16 * (prep.directory_height + 1) &&
          m.allocation_calls < 20 * (prep.directory_height + 1) &&
          r.expected_revision == revision + 1 &&
          litryn_editor_view_block_count(next) == prep.blocks_consumed + 1);
    litryn_editor_view_sharing_audit sharing;
    CHECK(litryn_editor_view_test_sharing(old, next, &sharing) == LITRYN_OK &&
          sharing.shared_owners == prep.owners_enumerated - 1 &&
          sharing.shared_page_descriptors == m.shared_page_descriptors &&
          sharing.height <= prep.directory_height + 2);
    CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) == LITRYN_OK);
    CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(audit_equal(&current, next));
    CHECK(check_relocation(&current, next, p.post, sharing.height));
    CHECK(independent_publication_oracle(&current, next, p.post, sharing.height));
    litryn_editor_caret_location_disposition location;
    litryn_editor_caret_location_reason reason;
    litryn_editor_visual_target target;
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), next, f.source,
                                            (litryn_source_id){SOURCE_ID}, r.expected_revision,
                                            r.expected_length, p.post, &location, &reason, &target,
                                            NULL) == LITRYN_OK &&
          target.kind == LITRYN_EDITOR_VISUAL_RUN && target.display_byte_offset == 0);
    litryn_authored_handle retired;
    CHECK(litryn_authored_locator_to_handle(p.result, facts.old_locator, &retired) ==
          (p.old_children == 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
    litryn_authored_presentation_certificate_destroy(p.certificate);
    p.certificate = NULL;
    CHECK(litryn_source_compact(f.source, r.expected_revision) == LITRYN_OK);
    CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                             (litryn_source_id){SOURCE_ID}));
    if (paragraph % 2 == 0)
    {
        litryn_editor_view_destroy(old);
        old = NULL;
        destroy(&f);
        CHECK(litryn_editor_view_block_at(next, paragraph, &block) == LITRYN_OK);
    }
    litryn_editor_view_destroy(current.full);
    litryn_editor_view_destroy(next);
    destroy_publication(&p);
    if (old != NULL)
    {
        CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK);
        litryn_editor_view_destroy(old);
        destroy(&f);
    }
    return true;
}

static bool paragraph_break_cases(void)
{
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t ending = 0; ending < 3; ++ending)
    {
        for (size_t route = 1; route <= 3; ++route)
        {
            char expected[64];
            const char *nl = endings[ending];
            if (route == 1)
                CHECK(snprintf(expected, sizeof(expected), "\\blankline{}%s%sHello", nl, nl) > 0);
            else if (route == 2)
                CHECK(snprintf(expected, sizeof(expected), "He%s%sllo", nl, nl) > 0);
            else
                CHECK(snprintf(expected, sizeof(expected), "Hello%s%s", nl, nl) > 0);
            CHECK(break_case("Hello", 5, 0,
                             route == 1   ? 0u
                             : route == 2 ? 2u
                                          : 5u,
                             (litryn_authored_paragraph_break_route)route,
                             (litryn_authored_edit_line_ending)ending, expected));
            char surrounded[96];
            char result[160];
            CHECK(snprintf(surrounded, sizeof(surrounded), "Left.%s%sHello%s%sRight.", nl, nl, nl,
                           nl) > 0);
            if (route == 1)
                CHECK(snprintf(result, sizeof(result), "Left.%s%s\\blankline{}%s%sHello%s%sRight.",
                               nl, nl, nl, nl, nl, nl) > 0);
            else if (route == 2)
                CHECK(snprintf(result, sizeof(result), "Left.%s%sHe%s%sllo%s%sRight.", nl, nl, nl,
                               nl, nl, nl) > 0);
            else
                CHECK(snprintf(result, sizeof(result), "Left.%s%sHello%s%sRight.", nl, nl, nl, nl) >
                      0);
            CHECK(break_case(surrounded, strlen(surrounded), 1,
                             route == 1   ? 0u
                             : route == 2 ? 2u
                                          : 5u,
                             (litryn_authored_paragraph_break_route)route,
                             (litryn_authored_edit_line_ending)ending, result));
        }
    }
    const size_t sizes[] = {10, 100, 1000, 10000};
    for (size_t size = 0; size < 4; ++size)
    {
        const size_t count = sizes[size];
        const size_t capacity = count * 24 + 128;
        char *source = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&source) ==
              LITRYN_OK);
        size_t n = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const char *text =
                i % 11 == 3 ? "\\strong{b} \\emph{e} \\strike{s} a*.\n\n" : "abcdef.\n\n";
            memcpy(source + n, text, strlen(text));
            n += strlen(text);
        }
        const char tail[] = "\\document\n\\format{}\n\\thing{}\nlast.\n";
        memcpy(source + n, tail, sizeof(tail) - 1);
        n += sizeof(tail) - 1;
        const size_t positions[] = {0, count / 2, count - 1};
        for (size_t position = 0; position < 3; ++position)
            for (size_t route = 1; route <= 3; ++route)
                CHECK(break_case(source, n, positions[position],
                                 route == 1   ? 0u
                                 : route == 2 ? 2u
                                              : 7u,
                                 (litryn_authored_paragraph_break_route)route,
                                 LITRYN_AUTHORED_EDIT_LINE_LF, NULL));
        if (count == 1000)
        {
            const size_t boundaries[] = {63, 64, 127, 128};
            for (size_t b = 0; b < 4; ++b)
                for (size_t route = 1; route <= 3; ++route)
                    CHECK(break_case(source, n, boundaries[b],
                                     route == 1   ? 0u
                                     : route == 2 ? 2u
                                                  : 7u,
                                     (litryn_authored_paragraph_break_route)route,
                                     LITRYN_AUTHORED_EDIT_LINE_LF, NULL));
        }
        litryn_deallocate(litryn_allocator_system(), source, capacity, 1);
    }
    /* Plain dense owners force physical 64-owner pages independently of rich
     * page-budget packing. START's normalized preceding owner is also covered. */
    char boundary_source[200 * 9];
    for (size_t i = 0; i < 200; ++i)
        memcpy(boundary_source + i * 9, "abcdef.\n\n", 9);
    const size_t boundaries[] = {63, 64, 65, 127, 128, 129};
    for (size_t i = 0; i < 6; ++i)
        for (size_t route = 1; route <= 3; ++route)
            CHECK(break_case(boundary_source, sizeof(boundary_source), boundaries[i],
                             route == 1   ? 0u
                             : route == 2 ? 2u
                                          : 7u,
                             (litryn_authored_paragraph_break_route)route,
                             LITRYN_AUTHORED_EDIT_LINE_LF, NULL));
    CHECK(break_case("Hello\n", 6, 0, 5, LITRYN_AUTHORED_PARAGRAPH_BREAK_END,
                     LITRYN_AUTHORED_EDIT_LINE_LF, "Hello\n\n"));
    const char unicode[] = "éλ😀a\xcc\x81Z\n\nbad \xff.\n\nlast.";
    CHECK(break_case(unicode, sizeof(unicode) - 1, 0, 8, LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE,
                     LITRYN_AUTHORED_EDIT_LINE_CRLF,
                     "éλ😀\r\n\r\na\xcc\x81Z\n\nbad \xff.\n\nlast."));
    return true;
}

static bool insertion_with_zero_and_empty_owners(void)
{
    const char source[] = "Before.\n\nBuffer.\n\n\\document\n\\format{}\n\\thing{}\n\\paragraph{}"
                          "\n\nAfter.\n\nTail.\n";
    for (size_t target = 0; target < 2; ++target)
    {
        fixture f;
        CHECK(build(&f, source, sizeof(source) - 1, true, true));
        litryn_editor_view *old = NULL;
        litryn_editor_view *next = NULL;
        litryn_editor_view_preparation_measurement prep;
        CHECK(prepare(&f, litryn_allocator_system(), &old, &prep));
        CHECK(prep.owners_enumerated == 8 && prep.blocks_consumed == 6 && prep.runs_consumed == 4);
        publication p = {0};
        CHECK(publish_literal(&f, old, target == 0 ? 0u : 3u, "X", &p, NULL));
        litryn_authored_presentation_facts facts;
        CHECK(litryn_authored_presentation_certificate_read(p.certificate, f.authored, p.result,
                                                            (litryn_source_id){SOURCE_ID},
                                                            &facts) == LITRYN_OK &&
              facts.owner_index == (target == 0 ? 0u : 7u));
        fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
        const litryn_editor_view_request r = request(&current);
        litryn_editor_view_update_measurement work;
        CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r,
                                                   p.certificate, &next, &work) == LITRYN_OK &&
              work.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && work.owners_shared == 7);
        CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
        CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) == LITRYN_OK);
        CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                                 (litryn_source_id){SOURCE_ID}));
        CHECK(audit_equal(&current, next));
        CHECK(check_relocation(&current, next, p.post, 3));
        litryn_editor_view_destroy(current.full);
        litryn_editor_view_destroy(next);
        litryn_editor_view_destroy(old);
        destroy_publication(&p);
        destroy(&f);
    }
    return true;
}

static bool local_authored_region_fallback(void)
{
    /* One LOCAL region is not one owner: this real publication also replaces
     * neighboring declaration/construct context. It must not be certified. */
    const char source[] = "Before.\n\n\\document\n\\format{}\n\\thing{}\n\\paragraph{}\nAfter.\n";
    fixture f;
    CHECK(build(&f, source, sizeof(source) - 1, true, true));
    litryn_editor_view *old = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, litryn_allocator_system(), &old, &prep));
    publication p = {0};
    CHECK(publish_literal(&f, old, 1, "X", &p, NULL));
    CHECK(p.old_children > 1 && p.new_children > 1 && p.certificate == NULL &&
          p.certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED &&
          p.certificate_work.reason == LITRYN_AUTHORED_PRESENTATION_REGION);
    fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
    const litryn_editor_view_request r = request(&current);
    litryn_editor_view *next = (litryn_editor_view *)(uintptr_t)1;
    litryn_editor_view_update_measurement work;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r, NULL, &next,
                                               &work) == LITRYN_OK &&
          work.mode == LITRYN_EDITOR_VIEW_NOT_APPLICABLE &&
          next == (litryn_editor_view *)(uintptr_t)1);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) == LITRYN_OK);
    next = NULL;
    CHECK(prepare(&current, litryn_allocator_system(), &next, &prep));
    CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                             (litryn_source_id){SOURCE_ID}));
    const char expected[] =
        "Before.\n\n\\document\n\\format{}\n\\thing{}\n\\paragraph{}\nAXfter.\n";
    char actual[sizeof(expected) - 1];
    CHECK(litryn_source_length(f.source) == sizeof(actual) &&
          litryn_source_copy(f.source, r.expected_revision, 0, sizeof(actual), actual) ==
              LITRYN_OK &&
          memcmp(actual, expected, sizeof(actual)) == 0);
    litryn_editor_view_destroy(current.full);
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(old);
    destroy_publication(&p);
    destroy(&f);
    return true;
}

static bool incremental_cases(void)
{
    const size_t sizes[] = {10, 100, 1000, 10000};
    const char *literals[] = {"X", "é", "λ", "😀", "*"};
    for (size_t s = 0; s < 4; ++s)
    {
        const size_t count = sizes[s];
        const size_t positions[] = {0, count / 2, count - 1};
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK(incremental_case(count, positions[i], literals[s], true));
        }
    }
    CHECK(incremental_case(200, 1, "{", true));
    CHECK(incremental_case(200, 63, "X", true));
    CHECK(incremental_case(200, 64, "X", true));
    CHECK(incremental_case(200, 127, "X", true));
    return true;
}

static bool incremental_failure_operation(litryn_editor_action_kind kind, size_t offset,
                                          const char *unit, bool configured_root,
                                          bool selected_range, size_t leaf_run, size_t range_length)
{
    char source[5000];
    const char *prefix = configured_root ? "\\document\n\n" : "";
    const size_t prefix_length = strlen(prefix);
    memcpy(source, prefix, prefix_length);
    const size_t width = strlen(unit);
    CHECK(width <= sizeof(source) / 200);
    size_t length = prefix_length;
    for (size_t i = 0; i < 200; ++i)
    {
        const char *item = unit;
        memcpy(source + length, item, strlen(item));
        length += strlen(item);
    }
    if (configured_root)
        source[length++] = '}';
    fixture f;
    CHECK(build(&f, source, length, true, false));
    test_allocator_state state = {0};
    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    litryn_editor_view_preparation_measurement preparation;
    CHECK(prepare(&f, test_allocator_make(&state), &old, &preparation));
    publication p = {0};
    litryn_editor_view_block selected;
    CHECK(litryn_editor_view_block_at(old, 100, &selected) == LITRYN_OK);
    const litryn_editor_visual_target target = {
        selected.empty ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK : LITRYN_EDITOR_VISUAL_RUN,
        selected.empty ? 100u : selected.first_run + leaf_run, offset};
    const litryn_editor_visual_range range = {target,
                                              {target.kind, target.index, offset + range_length}};
    CHECK(publish_target_operation(&f, old, target, kind, LITRYN_AUTHORED_EDIT_LINE_LF, "X", &p,
                                   NULL, selected_range ? &range : NULL));
    CHECK(p.certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED);
    fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
    const litryn_editor_view_request r = request(&current);
    const size_t before = state.attempts;
    litryn_editor_view_update_measurement m;
    CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r, p.certificate,
                                               &next, &m) == LITRYN_OK);
    const size_t allocations = state.attempts - before;
    const size_t retains = m.retained_calls;
    CHECK(allocations == m.allocation_calls);
    litryn_editor_view_destroy(next);
    const size_t old_live = state.live_count;
    for (size_t i = 1; i <= allocations; ++i)
    {
        state.fail_on_attempt = state.attempts + i;
        next = (litryn_editor_view *)(uintptr_t)1;
        m = (litryn_editor_view_update_measurement){.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r,
                                                   p.certificate, &next,
                                                   &m) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345 &&
              state.live_count == old_live && !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r,
                                                   p.certificate, &next, &m) == LITRYN_OK);
        CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK &&
              litryn_editor_view_persistent_check(next) == LITRYN_OK);
        litryn_editor_view_destroy(next);
    }
    for (size_t i = 1; i <= retains; ++i)
    {
        litryn_editor_view_test_fail_retain(old, i);
        next = (litryn_editor_view *)(uintptr_t)1;
        m = (litryn_editor_view_update_measurement){.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r,
                                                   p.certificate, &next, &m) == LITRYN_ERROR_LIMIT);
        CHECK(next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345 &&
              state.live_count == old_live);
        litryn_editor_view_test_fail_retain(old, 0);
        CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r,
                                                   p.certificate, &next, &m) == LITRYN_OK);
        CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
        litryn_editor_view_destroy(next);
    }
    if (selected_range || kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD ||
        kind == LITRYN_EDITOR_ACTION_DELETE_FORWARD)
    {
        /* Same bytes, revision and metadata are not the same source object. */
        litryn_source *other_source = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), source, length, &other_source) ==
              LITRYN_OK);
        const litryn_source_edit edit = {.start = p.change.old_start,
                                         .delete_length = p.change.old_length,
                                         .insert = p.payload,
                                         .insert_length = p.change.new_length};
        CHECK(litryn_source_apply(other_source, 1, &edit, 1) == LITRYN_OK);
        litryn_editor_view_request wrong_source = r;
        wrong_source.source = other_source;
        next = (litryn_editor_view *)(uintptr_t)1;
        m = (litryn_editor_view_update_measurement){.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &wrong_source,
                                                   p.certificate, &next,
                                                   &m) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345 &&
              state.live_count == old_live);
        litryn_source_destroy(other_source);
    }
    if (selected_range)
        for (size_t field = 0; field < 6; ++field)
        {
            next = (litryn_editor_view *)(uintptr_t)1;
            m = (litryn_editor_view_update_measurement){.allocated_bytes = 12345};
            CHECK(litryn_authored_presentation_test_deletion(p.certificate, field) == LITRYN_OK);
            CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r,
                                                       p.certificate, &next,
                                                       &m) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345 &&
                  state.live_count == old_live);
            CHECK(litryn_authored_presentation_test_deletion(p.certificate, field) == LITRYN_OK);
        }
    next = (litryn_editor_view *)(uintptr_t)1;
    m = (litryn_editor_view_update_measurement){.allocated_bytes = 12345};
    CHECK(litryn_authored_presentation_test_gap(p.certificate, false) == LITRYN_OK);
    CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r, p.certificate,
                                               &next, &m) == LITRYN_ERROR_INVALID_ARGUMENT &&
          next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345 &&
          state.live_count == old_live);
    CHECK(litryn_authored_presentation_test_gap(p.certificate, true) == LITRYN_OK);
    CHECK(litryn_authored_presentation_test_body(p.certificate, false) == LITRYN_OK);
    CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r, p.certificate,
                                               &next, &m) == LITRYN_ERROR_INVALID_ARGUMENT &&
          next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345 &&
          state.live_count == old_live);
    CHECK(litryn_authored_presentation_test_body(p.certificate, true) == LITRYN_OK);
    const litryn_u64 publication_number = f.syntax->publication;
    ++f.syntax->publication;
    CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r, p.certificate,
                                               &next, &m) == LITRYN_ERROR_INVALID_ARGUMENT &&
          next == (litryn_editor_view *)(uintptr_t)1 && m.allocated_bytes == 12345);
    f.syntax->publication = publication_number;
    CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), old, &r, NULL, &next,
                                               &m) == LITRYN_OK &&
          m.mode == LITRYN_EDITOR_VIEW_NOT_APPLICABLE &&
          m.reason == LITRYN_EDITOR_VIEW_UPDATE_NO_CERTIFICATE &&
          next == (litryn_editor_view *)(uintptr_t)1);
    fixture other;
    CHECK(build(&other, "x.\n\ny.\n", 7, true, false));
    litryn_authored_presentation_facts facts;
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, other.authored, p.result,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, f.authored, other.authored,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_authored_result *same_domain_old = NULL;
    litryn_authored_result *same_domain_new = NULL;
    CHECK(litryn_authored_reuse_test_rekey(f.authored, UINT64_C(1) << 28, &same_domain_old) ==
          LITRYN_OK);
    CHECK(litryn_authored_reuse_test_rekey(p.result, UINT64_C(1) << 28, &same_domain_new) ==
          LITRYN_OK);
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, same_domain_old, p.result,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, f.authored, same_domain_new,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_authored_result_destroy(same_domain_old);
    litryn_authored_result_destroy(same_domain_new);
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, f.authored, p.result,
                                                        (litryn_source_id){SOURCE_ID + 1},
                                                        &facts) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_editor_view_update_measurement unchanged;
    next = (litryn_editor_view *)(uintptr_t)1;
    CHECK(litryn_editor_view_update_persistent(test_allocator_make(&state), f.full, &r,
                                               p.certificate, &next, &unchanged) == LITRYN_OK &&
          unchanged.reason == LITRYN_EDITOR_VIEW_UPDATE_FLAT_VIEW &&
          next == (litryn_editor_view *)(uintptr_t)1);

    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r, p.certificate,
                                               &next, &unchanged) == LITRYN_OK &&
          unchanged.mode == LITRYN_EDITOR_VIEW_NOT_APPLICABLE &&
          unchanged.reason == LITRYN_EDITOR_VIEW_UPDATE_ALLOCATOR &&
          next == (litryn_editor_view *)(uintptr_t)1);
    litryn_editor_view_destroy(old);
    destroy_publication(&p);
    destroy(&other);
    destroy(&f);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool incremental_failure_case_body(litryn_editor_action_kind kind, size_t offset,
                                          const char *unit, bool configured_root)
{
    return incremental_failure_operation(kind, offset, unit, configured_root, false, 0, 2);
}

static bool incremental_failure_sweep(litryn_editor_action_kind kind, size_t offset)
{
    return incremental_failure_case_body(kind, offset, "x.\n\n", false);
}

static bool certificate_failure_source(litryn_editor_action_kind kind, size_t offset,
                                       const char *source)
{
    fixture f;
    CHECK(build(&f, source, strlen(source), true, false));
    litryn_editor_view_destroy(f.full);
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    test_allocator_state state = {0};
    CHECK(litryn_authored_update_initialize(test_allocator_make(&state), f.source, f.syntax,
                                            (litryn_source_id){SOURCE_ID}, &f.authored, &f.sidecar,
                                            NULL) == LITRYN_OK);
    const litryn_editor_view_request r = request(&f);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &f.full) == LITRYN_OK);
    litryn_editor_view *old = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, litryn_allocator_system(), &old, &prep));
    publication p = {0};
    CHECK(publish_action(&f, old, 0, offset, kind, LITRYN_AUTHORED_EDIT_LINE_LF, "X", &p, &state));
    litryn_editor_view_destroy(old);
    destroy_publication(&p);
    destroy(&f);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations &&
          !state.metadata_error);
    return true;
}

static bool certificate_failure_body(litryn_editor_action_kind kind, size_t offset,
                                     bool configured_root)
{
    return certificate_failure_source(
        kind, offset, configured_root ? "\\document\n\nOne.\n\nTwo.\n " : "One.\n\nTwo.\n");
}

static bool certificate_failure(litryn_editor_action_kind kind, size_t offset)
{
    return certificate_failure_body(kind, offset, false);
}

typedef struct history_counter
{
    size_t allocations, releases, live, peak;
} history_counter;

static void *history_allocate(void *user, size_t size, size_t alignment)
{
    history_counter *c = user;
    void *out = NULL;
    if (size > SIZE_MAX - c->live ||
        litryn_allocate(litryn_allocator_system(), size, alignment, &out) != LITRYN_OK)
    {
        return NULL;
    }
    ++c->allocations;
    c->live += size;
    if (c->live > c->peak)
        c->peak = c->live;
    return out;
}

static void history_release(void *user, void *memory, size_t size, size_t alignment)
{
    history_counter *c = user;
    if (memory != NULL)
    {
        if (c->live < size)
            abort();
        ++c->releases;
        c->live -= size;
        litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
    }
}

static bool insertion_history(bool mixed)
{
    char source[768];
    for (size_t i = 0; i < 128; ++i)
        memcpy(source + i * 6, "abc.\n\n", 6);
    fixture f;
    CHECK(build(&f, source, sizeof(source), true, true));
    const litryn_u64 initial_revision = litryn_source_revision(f.source);
    history_counter count = {0};
    const litryn_allocator a = {
        .user = &count, .allocate = history_allocate, .deallocate = history_release};
    litryn_editor_view *view = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, a, &view, &prep));
    litryn_editor_view_destroy(f.full);
    f.full = NULL;
    size_t inserts[128] = {0};
    for (size_t i = 0; i < 1000; ++i)
    {
        const size_t paragraph =
            mixed ? ((i / 3) % 2 == 0 ? 63 : (i / 3) * 37 % 128) : i * 37 % 128;
        const bool deleting = mixed && i % 3 == 2;
        if (deleting)
            --inserts[paragraph];
        else
            ++inserts[paragraph];
        litryn_editor_view_block block;
        CHECK(litryn_editor_view_block_at(view, paragraph, &block) == LITRYN_OK);
        publication p = {0};
        if (deleting)
        {
            CHECK(publish_action(&f, view, block.first_run, (i / 3) % 2 == 0 ? 2 : 1,
                                 (i / 3) % 2 == 0 ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                                  : LITRYN_EDITOR_ACTION_DELETE_FORWARD,
                                 LITRYN_AUTHORED_EDIT_LINE_LF, "", &p, NULL));
        }
        else
            CHECK(publish_literal(&f, view, block.first_run, "X", &p, NULL));
        fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
        const litryn_editor_view_request r = request(&current);
        litryn_editor_view *next = NULL;
        litryn_editor_view_update_measurement m;
        CHECK(litryn_editor_view_update_persistent(a, view, &r, p.certificate, &next, &m) ==
              LITRYN_OK);
        CHECK(m.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && m.owners_rebuilt == 1 &&
              m.profile_projections_attempted == 1 && m.payload_pages_allocated == 1 &&
              r.expected_revision == initial_revision + i + 1);
        litryn_editor_view_sharing_audit sharing;
        CHECK(litryn_editor_view_test_sharing(view, next, &sharing) == LITRYN_OK &&
              sharing.shared_owners == 127 && sharing.height <= 10 &&
              sharing.page_descriptors <= 128);
        litryn_authored_presentation_certificate_destroy(p.certificate);
        p.certificate = NULL;
        CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
        litryn_editor_caret_location_disposition location;
        litryn_editor_caret_location_reason reason;
        litryn_editor_visual_target relocated;
        litryn_editor_caret_location_measurement work;
        CHECK(litryn_editor_caret_locate_source(
                  a, next, f.source, (litryn_source_id){SOURCE_ID}, r.expected_revision,
                  r.expected_length, p.post, &location, &reason, &relocated, &work) == LITRYN_OK);
        CHECK(location == LITRYN_EDITOR_CARET_LOCATION_FOUND && relocated.index == paragraph &&
              relocated.display_byte_offset == (deleting ? 1u : 2u) &&
              p.post.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
              work.directory_nodes_probed <= sharing.height);
        if (i % 50 == 0 || i == 999)
        {
            CHECK(litryn_source_compact(f.source, r.expected_revision) == LITRYN_OK);
            CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) ==
                  LITRYN_OK);
            CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                                     (litryn_source_id){SOURCE_ID}));
            CHECK(carets_equal(&current, next, false, sharing.height));
            litryn_editor_view_destroy(current.full);
        }
        /* Independent exact byte model, outside publication work. */
        char expected[1768];
        char actual[1768];
        size_t length = 0;
        for (size_t j = 0; j < 128; ++j)
        {
            expected[length++] = 'a';
            memset(expected + length, 'X', inserts[j]);
            length += inserts[j];
            memcpy(expected + length, "bc.\n\n", 5);
            length += 5;
        }
        CHECK(length == r.expected_length &&
              litryn_source_copy(f.source, r.expected_revision, 0, length, actual) == LITRYN_OK &&
              memcmp(actual, expected, length) == 0);
        litryn_editor_view_destroy(view);
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.authored);
        view = next;
        f.authored = p.result;
        f.sidecar = p.sidecar;
        CHECK(count.live < 500000 && count.peak < 600000);
    }
    litryn_editor_view_destroy(view);
    destroy(&f);
    CHECK(count.live == 0 && count.allocations == count.releases);
    return true;
}

static bool paragraph_break_history(void)
{
    char source[1024 * 9];
    for (size_t i = 0; i < 1024; ++i)
        memcpy(source + i * 9, "abcdef.\n\n", 9);
    fixture f;
    CHECK(build(&f, source, sizeof(source), true, true));
    const litryn_u64 revision = litryn_source_revision(f.source);
    history_counter count = {0};
    const litryn_allocator a = {
        .user = &count, .allocate = history_allocate, .deallocate = history_release};
    litryn_editor_view *view = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, a, &view, &prep));
    litryn_editor_view_destroy(f.full);
    f.full = NULL;
    for (size_t i = 0; i < 1000; ++i)
    {
        litryn_editor_view_block block;
        CHECK(litryn_editor_view_block_at(view, i * 2, &block) == LITRYN_OK);
        publication p = {0};
        CHECK(publish_action(&f, view, block.first_run, 2, LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK,
                             LITRYN_AUTHORED_EDIT_LINE_LF, "", &p, NULL));
        fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
        const litryn_editor_view_request r = request(&current);
        litryn_editor_view *next = NULL;
        litryn_editor_view_update_measurement m;
        CHECK(litryn_editor_view_update_persistent(a, view, &r, p.certificate, &next, &m) ==
                  LITRYN_OK &&
              m.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && m.owners_rebuilt == 2 &&
              m.profile_projections_attempted == 2 && m.payload_pages_allocated == 1 &&
              m.owners_shared == 1024 + i - 1 && r.expected_revision == revision + i + 1 &&
              litryn_editor_view_block_count(next) == 1024 + i + 1);
        litryn_authored_presentation_certificate_destroy(p.certificate);
        p.certificate = NULL;
        CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
        litryn_editor_caret_location_disposition disposition;
        litryn_editor_caret_location_reason reason;
        litryn_editor_visual_target target;
        litryn_editor_caret_location_measurement work;
        CHECK(litryn_editor_caret_locate_source(
                  a, next, f.source, (litryn_source_id){SOURCE_ID}, r.expected_revision,
                  r.expected_length, p.post, &disposition, &reason, &target, &work) == LITRYN_OK &&
              disposition == LITRYN_EDITOR_CARET_LOCATION_FOUND && target.index == i * 2 + 1 &&
              target.display_byte_offset == 0 && work.directory_nodes_probed <= 18);
        if (i % 100 == 0 || i == 999)
        {
            litryn_editor_view_sharing_audit sharing;
            CHECK(litryn_editor_view_test_sharing(view, next, &sharing) == LITRYN_OK &&
                  sharing.shared_owners == 1024 + i - 1 && sharing.height <= 18 &&
                  sharing.page_descriptors <= prep.directory_leaves + i * 2 + 3);
            CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) ==
                  LITRYN_OK);
            CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                                     (litryn_source_id){SOURCE_ID}));
            litryn_editor_view_destroy(current.full);
        }
        char expected[12288];
        char actual[12288];
        size_t length = 0;
        for (size_t j = 0; j < 1024; ++j)
        {
            const char *text = j <= i ? "ab\n\ncdef.\n\n" : "abcdef.\n\n";
            memcpy(expected + length, text, strlen(text));
            length += strlen(text);
        }
        CHECK(length == r.expected_length &&
              litryn_source_copy(f.source, r.expected_revision, 0, length, actual) == LITRYN_OK &&
              memcmp(expected, actual, length) == 0);
        litryn_editor_view_destroy(view);
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.authored);
        view = next;
        f.authored = p.result;
        f.sidecar = p.sidecar;
        CHECK(count.live < 5000000 && count.peak < 6000000);
    }
    litryn_editor_view_destroy(view);
    destroy(&f);
    CHECK(count.live == 0 && count.allocations == count.releases);
    return true;
}

static bool generic_replacement_has_no_deletion_proof(void)
{
    static const char *sources[] = {"abc", "a\\strong{bc}d", "ab\\newline{}c"};
    for (size_t variant = 0; variant < 3; ++variant)
    {
        fixture f;
        const char *source = sources[variant];
        CHECK(build(&f, source, strlen(source), true, false));
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(f.full, variant == 1 ? 1 : 0, &run) == LITRYN_OK);
        const litryn_authored_text_edit_request r = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = strlen(source),
            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
            .target = run.text,
            .selection = {.start = variant == 1 ? 10 : 1,
                          .length = 1,
                          .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
        litryn_authored_text_edit_plan *edit = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        {
            CHECK(litryn_authored_text_edit_plan_create(litryn_allocator_system(), &r, &edit,
                                                        &disposition, &capability,
                                                        NULL) == LITRYN_OK &&
                  disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        }
        litryn_text_transition transition;
        CHECK(litryn_authored_text_edit_plan_transition(edit, &transition) == LITRYN_OK);
        bool marked = true;
        litryn_authored_handle owner;
        size_t bytes = 1;
        size_t spans = 1;
        CHECK(litryn_authored_text_edit_plan_deletion_proof(edit, f.authored, f.source, &transition,
                                                            &marked, &owner, &bytes,
                                                            &spans) == LITRYN_OK &&
              !marked && !litryn_authored_handle_is_valid(owner) && bytes == 0 && spans == 0);
        litryn_authored_text_edit_plan_destroy(edit);
        destroy(&f);
    }
    return true;
}

static bool component_plans_have_no_break_proof(void)
{
    fixture f;
    CHECK(build(&f, "Hello", 5, true, false));
    litryn_editor_view_block block;
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_block_at(f.full, 0, &block) == LITRYN_OK &&
          litryn_editor_view_run_at(f.full, 0, &run) == LITRYN_OK);
    const litryn_authored_paragraph_split_request split = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f.source),
        .expected_length = 5,
        .paragraph = block.owner,
        .text = run.text,
        .selection = {.start = 2,
                      .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        .line_ending = LITRYN_AUTHORED_EDIT_LINE_LF};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(litryn_authored_paragraph_split_plan_create(litryn_allocator_system(), &split, &plan,
                                                      &disposition, &capability,
                                                      NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_text_transition transition;
    CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
    litryn_authored_paragraph_break_route route;
    litryn_authored_handle owner;
    CHECK(litryn_authored_text_edit_plan_paragraph_break_proof(
              plan, f.authored, f.source, &transition, &route, &owner, NULL, NULL) == LITRYN_OK &&
          route == LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE && !litryn_authored_handle_is_valid(owner));
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                              &evidence) == LITRYN_OK);
    litryn_authored_update_plan *update = NULL;
    CHECK(litryn_authored_update_plan_create(f.authored, f.sidecar, f.source, f.syntax,
                                             (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                             &update) == LITRYN_OK &&
          litryn_authored_update_plan_lower(update) == LITRYN_OK);
    publication p = {0};
    CHECK(litryn_authored_update_plan_publish(update, &p.result, &p.sidecar) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_certify_presentation(update, plan, &p.certificate,
                                                           &p.certificate_work) == LITRYN_OK &&
          p.certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED &&
          p.certificate_work.reason == LITRYN_AUTHORED_PRESENTATION_COMMAND &&
          p.certificate == NULL);
    litryn_authored_update_plan_destroy(update);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_syntax_evidence_destroy(evidence);
    destroy_publication(&p);
    destroy(&f);
    return true;
}

static bool deletion_placement_neighbors(void);

static bool configured_root_operation(const char *source, size_t run,
                                      litryn_editor_action_kind kind)
{
    fixture f;
    CHECK(build(&f, source, strlen(source), true, true));
    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, litryn_allocator_system(), &old, &prep));
    publication p = {0};
    CHECK(publish_action(&f, old, run, kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD ? 2u : 1u, kind,
                         LITRYN_AUTHORED_EDIT_LINE_LF, "X", &p, NULL));
    CHECK(p.certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED);
    fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
    const litryn_editor_view_request r = request(&current);
    litryn_editor_view_update_measurement work;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r, p.certificate,
                                               &next, &work) == LITRYN_OK);
    CHECK(work.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && work.owners_rebuilt == 1);
    litryn_editor_view_sharing_audit sharing;
    CHECK(litryn_editor_view_test_sharing(old, next, &sharing) == LITRYN_OK &&
          sharing.shared_owners == prep.owners_enumerated - 1);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &r, &current.full) == LITRYN_OK);
    CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                             (litryn_source_id){SOURCE_ID}));
    CHECK(litryn_editor_view_persistent_check(next) == LITRYN_OK);
    CHECK(check_relocation(&current, next, p.post, prep.directory_height + 2));
    CHECK(independent_publication_oracle(&current, next, p.post, prep.directory_height + 2));
    CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK);
    CHECK(litryn_source_compact(f.source, r.expected_revision) == LITRYN_OK);
    CHECK(editor_views_equal(current.full, next, p.result, p.result, f.source,
                             (litryn_source_id){SOURCE_ID}));
    litryn_editor_view_destroy(current.full);
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(old);
    destroy_publication(&p);
    destroy(&f);
    return true;
}

static bool configured_root_case(const char *source, size_t run)
{
    CHECK(configured_root_operation(source, run, LITRYN_EDITOR_ACTION_INSERT_LITERAL));
    CHECK(configured_root_operation(source, run, LITRYN_EDITOR_ACTION_DELETE_BACKWARD));
    CHECK(configured_root_operation(source, run, LITRYN_EDITOR_ACTION_DELETE_FORWARD));
    return true;
}

static bool root_configuration_publication(void)
{
    static const char endings[][3] = {"\n", "\r\n", "\r"};
    for (size_t e = 0; e < 3; ++e)
    {
        const char *nl = endings[e];
        for (size_t count = 1; count <= 3; count += 2)
        {
            char source[512];
            size_t length =
                (size_t)snprintf(source, sizeof(source), "-- preamble%s\\document  %s", nl, nl);
            for (size_t i = 0; i < count; ++i)
                length +=
                    (size_t)snprintf(source + length, sizeof(source) - length, "Hello%s%s", nl, nl);
            CHECK(snprintf(source + length, sizeof(source) - length, "%s", nl) > 0);
            for (size_t i = 0; i < count; ++i)
            {
                CHECK(configured_root_case(source, i));
                for (size_t route = 1; route <= 3; ++route)
                {
                    const char *selected = strstr(source, "Hello") + i * (5 + 2 * strlen(nl));
                    char replacement[64];
                    char expected[640];
                    if (route == 1)
                        CHECK(snprintf(replacement, sizeof(replacement), "\\blankline{}%s%sHello",
                                       nl, nl) > 0);
                    else if (route == 2)
                        CHECK(snprintf(replacement, sizeof(replacement), "He%s%sllo", nl, nl) > 0);
                    else
                        CHECK(snprintf(replacement, sizeof(replacement), "Hello%s%s", nl, nl) > 0);
                    CHECK(snprintf(expected, sizeof(expected), "%.*s%s%s", (int)(selected - source),
                                   source, replacement,
                                   selected + 5 + (route == 3 ? 2 * strlen(nl) : 0)) > 0);
                    CHECK(break_case(source, strlen(source), i,
                                     route == 1   ? 0u
                                     : route == 2 ? 2u
                                                  : 5u,
                                     (litryn_authored_paragraph_break_route)route,
                                     (litryn_authored_edit_line_ending)e, expected));
                }
            }
        }
    }
    CHECK(configured_root_case("\\document\nHello ", 0));
    CHECK(configured_root_case("Hello\n\n\\paragraph{Content}", 0));
    CHECK(configured_root_case("Hello\n\n\\paragraph(style: true){Content}", 0));
    CHECK(configured_root_case("\\document\nHello\n\n\\paragraph(style: true){Content} ", 0));
    CHECK(configured_root_case("\\style(basic, font-size: 12pt,)\n\\document(style: basic) \n"
                               "== Heading\n\nHello\n\n\\heading(level: 7){After}\n ",
                               0));
    CHECK(incremental_failure_case_body(LITRYN_EDITOR_ACTION_INSERT_LITERAL, 1, "x.\n\n", true));
    CHECK(certificate_failure_body(LITRYN_EDITOR_ACTION_INSERT_LITERAL, 1, true));
    CHECK(incremental_failure_case_body(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 2, "x.\n\n", true));
    CHECK(incremental_failure_case_body(LITRYN_EDITOR_ACTION_DELETE_FORWARD, 1, "x.\n\n", true));
    CHECK(certificate_failure_body(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 2, true));
    CHECK(certificate_failure_body(LITRYN_EDITOR_ACTION_DELETE_FORWARD, 1, true));
    /* Only MIDDLE retains the ordinary split certificate. Edge and gap failure
     * atomicity is exercised through source plans and the host coordinator. */
    for (size_t offset = 1; offset <= 1; ++offset)
    {
        CHECK(incremental_failure_case_body(LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, offset, "x.\n\n",
                                            true));
        CHECK(certificate_failure_body(LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, offset, true));
    }
    return true;
}

static bool explicit_shell_controls(void)
{
    const char initial[] = "\\document\n\nHello\n\nTail\n\n \n";
    const litryn_source_edit changes[] = {
        {.start = 1, .delete_length = 8, .insert = "other", .insert_length = 5},
        {.start = 9, .insert = "(", .insert_length = 1},
        {.start = 9, .insert = "{bad}", .insert_length = 5},
        {.start = 8, .delete_length = 5},
        {.start = sizeof(initial) - 1, .insert = "\\document{}", .insert_length = 11},
        {.start = 9, .insert = "(page: 2)", .insert_length = 9}};
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i)
    {
        fixture f;
        CHECK(build(&f, initial, sizeof(initial) - 1, true, false));
        const litryn_editor_action_request action = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .view = f.full,
            .source_id = {SOURCE_ID},
            .expected_revision = 1,
            .expected_length = sizeof(initial) - 1,
            .target = {LITRYN_EDITOR_VISUAL_RUN, 0, 1},
            .kind = LITRYN_EDITOR_ACTION_INSERT_LITERAL,
            .as.insert_literal = {.bytes = "X", .length = 1}};
        litryn_authored_text_edit_plan *edit = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability authored_capability;
        litryn_editor_action_resolution resolution;
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &action, &edit,
                                               &disposition, &capability, &authored_capability,
                                               &resolution, NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        CHECK(litryn_source_apply(f.source, 1, &changes[i], 1) == LITRYN_OK);
        const litryn_text_change change = {changes[i].start, changes[i].delete_length,
                                           changes[i].insert_length};
        const litryn_text_transition transition = {.old_revision = 1,
                                                   .new_revision = 2,
                                                   .old_length = sizeof(initial) - 1,
                                                   .new_length = litryn_source_length(f.source),
                                                   .changes = &change,
                                                   .count = 1};
        CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_update_plan *update = NULL;
        publication p = {0};
        CHECK(litryn_authored_update_plan_create(f.authored, f.sidecar, f.source, f.syntax,
                                                 (litryn_source_id){SOURCE_ID}, &transition,
                                                 evidence, &update) == LITRYN_OK);
        CHECK(litryn_authored_update_plan_lower(update) == LITRYN_OK &&
              litryn_authored_update_plan_publish(update, &p.result, &p.sidecar) == LITRYN_OK);
        CHECK(litryn_authored_update_plan_measure(update).reason != LITRYN_AUTHORED_UPDATE_LOCAL);
        litryn_authored_presentation_certificate *sentinel =
            (litryn_authored_presentation_certificate *)(uintptr_t)1;
        litryn_authored_presentation_measurement work = {.allocated_bytes = 12345};
        CHECK(litryn_authored_update_plan_certify_presentation(update, edit, &sentinel, &work) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == (litryn_authored_presentation_certificate *)(uintptr_t)1 &&
              work.allocated_bytes == 12345);
        litryn_authored_update_plan_destroy(update);
        litryn_authored_text_edit_plan_destroy(edit);
        litryn_syntax_evidence_destroy(evidence);
        destroy_publication(&p);
        destroy(&f);
    }
    return true;
}

static bool deletion_owner_association(void)
{
    fixture f;
    CHECK(build(&f, "a\\newline{}b\n\nTail", 18, true, false));
    litryn_editor_view_run run;
    litryn_editor_view_block other;
    CHECK(litryn_editor_view_run_at(f.full, 1, &run) == LITRYN_OK);
    CHECK(litryn_editor_view_block_at(f.full, 1, &other) == LITRYN_OK);
    const litryn_authored_paragraph_text_request request = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 18,
        .paragraph = other.owner,
        .text = run.text,
        .selection = {1, 10, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    for (size_t kind = 0; kind < 2; ++kind)
    {
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        CHECK(litryn_authored_delete_plan_create(
                  litryn_allocator_system(), &request,
                  kind ? LITRYN_AUTHORED_DELETE_SELECTION : LITRYN_AUTHORED_DELETE_GRAPHEME, false,
                  true, &plan, &disposition, &capability, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1);
    }
    destroy(&f);
    return true;
}

static bool selected_deletion_publication(void)
{
    CHECK(deletion_owner_association());

    static const struct
    {
        const char *before, *after, *payload;
        size_t first, start, last, end, edit_start, removed, post;
        bool before_affinity;
    } cases[] = {
        {"abcdef", "abef", "", 0, 2, 0, 4, 2, 2, 2, false},
        {"abcdef\n\n\\strong{bold}\n\n\\blankline{}\n\n= Heading\n\n\\thing{}",
         "abef\n\n\\strong{bold}\n\n\\blankline{}\n\n= Heading\n\n\\thing{}", "", 0, 2, 0, 4, 2, 2,
         2, false},
        {"aa www zz\n", "aa \\space{}zz\n", "\\space{}", 0, 3, 0, 6, 3, 4, 3, false},
        {"a\\space{}\\space{}b", "ab", "", 1, 0, 2, 1, 1, 16, 1, false},
        {"abcdef", "cdef", "", 0, 0, 0, 2, 0, 2, 0, false},
        {"abcdef", "abcd", "", 0, 4, 0, 6, 4, 2, 4, false},
        {"Hello   \r\n    world", "Helloworld", "", 1, 0, 1, 1, 5, 9, 5, false},
        {"a\\!b", "ab", "", 1, 0, 1, 1, 1, 2, 1, false},
        {"ae\xcc\x81zb", "ab", "", 0, 1, 0, 5, 1, 4, 1, false},
        {"a👩‍💻b", "ab", "", 0, 1, 0, 12, 1, 11, 1, false},
        {"x1. next", "1. next", "", 0, 0, 0, 1, 0, 1, 0, false},

        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hllo \\strong{Litryn} — café λ 😀 *.", "", 0, 1,
         0, 2, 1, 1, 1, false},
        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hello \\strong{Liryn} — café λ 😀 *.", "", 1, 2,
         1, 3, 16, 1, 16, false},
        {"Hello \\strong{Litryn} — café λ 😀 *.", "Hello \\strong{Litryn} — caé λ 😀 *.", "", 2, 7,
         2, 8, 28, 1, 28, false},
        {"a\\strong{bcd}e", "a\\strong{bd}e", "", 1, 1, 1, 2, 10, 1, 10, false},
        {"a\\strong{X}b", "ab", "", 1, 0, 1, 1, 1, 10, 1, false},
        {"Hello \\strong{X} world", "Hello \\space{}world", "\\space{}", 1, 0, 1, 1, 6, 11, 6,
         false},
        {"a\\emph{bc}d", "a\\emph{c}d", "", 1, 0, 1, 1, 7, 1, 7, true},
        {"a\\strike{bc}d", "a\\strike{b}d", "", 1, 1, 1, 2, 10, 1, 10, false},
        {"a\\strong{\\emph{X}}b", "ab", "", 1, 0, 1, 1, 1, 17, 1, false},
        {"a\\newline{}b", "ab", "", 1, 0, 1, 1, 1, 10, 1, false},
        {"a   \\newline{}   b", "   \\newline{}   b", "", 0, 0, 0, 1, 0, 1, 3, true},
        {"a   \\newline{}   b", "a   \\newline{}   ", "", 2, 0, 2, 1, 17, 1, 14, false},
        {"a\\newline{}   X   \\newline{}b", "a\\newline{}      \\newline{}b", "", 2, 0, 2, 1, 14, 1,
         17, false},
        {"\\newline{}\\newline{}", "\\newline{}", "", 0, 0, 0, 1, 0, 10, 0, true},
        {"\\newline{}\\newline{}", "\\newline{}", "", 1, 0, 1, 1, 10, 10, 10, false},
    };

    for (size_t body = 0; body < 2; ++body)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
            for (size_t route = 0; route < (i < 11 ? 1u : 3u); ++route)
            {
                char before[256];
                char after[256];
                const char *prefix = body ? "\\document\n\n" : "";
                const char *suffix = body ? "\n " : "";
                const size_t base = strlen(prefix);
                snprintf(before, sizeof(before), "%s%s%s", prefix, cases[i].before, suffix);
                snprintf(after, sizeof(after), "%s%s%s", prefix, cases[i].after, suffix);
                fixture f;
                CHECK(build(&f, before, strlen(before), true, true));
                litryn_editor_view *old = NULL;
                litryn_editor_view *next = NULL;
                litryn_editor_view_preparation_measurement preparation;
                CHECK(prepare(&f, litryn_allocator_system(), &old, &preparation));
                const litryn_editor_visual_range range = {
                    {LITRYN_EDITOR_VISUAL_RUN, cases[i].first, cases[i].start},
                    {LITRYN_EDITOR_VISUAL_RUN, cases[i].last, cases[i].end}};
                publication p = {0};
                CHECK(publish_target_operation(&f, old, route == 1 ? range.end : range.start,
                                               route == 2 ? LITRYN_EDITOR_ACTION_DELETE_FORWARD
                                                          : LITRYN_EDITOR_ACTION_DELETE_BACKWARD,
                                               LITRYN_AUTHORED_EDIT_LINE_LF, "", &p, NULL,
                                               route == 0 ? &range : NULL));
                CHECK(p.certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED);
                CHECK(p.edit_count == 1 && p.change.old_start == base + cases[i].edit_start &&
                      p.change.old_length == cases[i].removed &&
                      p.change.new_length == strlen(cases[i].payload));
                CHECK(memcmp(p.payload, cases[i].payload, p.change.new_length) == 0);
                CHECK(p.post.position == base + cases[i].post &&
                      p.post.affinity == ((cases[i].before_affinity || cases[i].post == 0)
                                              ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                              : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
                CHECK(p.old_children == 1 && p.new_children == 1);
                char actual[256];
                CHECK(litryn_source_length(f.source) == strlen(after));
                CHECK(litryn_source_copy(f.source, p.post.revision, 0, strlen(after), actual) ==
                      LITRYN_OK);
                CHECK(memcmp(actual, after, strlen(after)) == 0);
                fixture current = {.source = f.source, .syntax = f.syntax, .authored = p.result};
                const litryn_editor_view_request r = request(&current);
                litryn_editor_view_update_measurement work;
                /* The shared helper destroyed edit/update/evidence plans already. */
                CHECK(litryn_source_compact(f.source, p.post.revision) == LITRYN_OK);
                CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), old, &r,
                                                           p.certificate, &next,
                                                           &work) == LITRYN_OK);
                CHECK(work.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && work.owners_rebuilt == 1 &&
                      work.owners_shared == preparation.owners_enumerated - 1 &&
                      work.profile_projections_attempted == 1);
                CHECK(independent_publication_oracle(&current, next, p.post,
                                                     preparation.directory_height + 2));
                CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK);
                litryn_editor_view_destroy(next);
                litryn_editor_view_destroy(old);
                destroy_publication(&p);
                destroy(&f);
            }
    for (size_t body = 0; body < 2; ++body)
    {
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 2, "abcdef\n\n",
                                            body != 0, true, 0, 2));
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 3, "aa ww zz\n\n",
                                            body != 0, true, 0, 2));
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 0,
                                            "a\\strong{bc}d\n\n", body != 0, true, 1, 1));
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 0,
                                            "Hello \\strong{X} world\n\n", body != 0, true, 1, 1));
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 0,
                                            "a\\newline{}b\n\n", body != 0, true, 1, 1));
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 0,
                                            "a   \\newline{}   b\n\n", body != 0, true, 2, 1));
        CHECK(incremental_failure_operation(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 1,
                                            "a\\strong{X}b\n\n", body != 0, false, 1, 1));
    }
    return true;
}

static bool all_tests(void)
{
    CHECK(incremental_failure_case_body(LITRYN_EDITOR_ACTION_INSERT_LITERAL, 1, "a\\space{}b\n\n",
                                        false));
    CHECK(incremental_failure_case_body(LITRYN_EDITOR_ACTION_DELETE_FORWARD, 1, "a\\space{}b\n\n",
                                        false));
    CHECK(
        certificate_failure_source(LITRYN_EDITOR_ACTION_INSERT_LITERAL, 1, "a\\space{}b\n\nTail."));

    CHECK(root_configuration_publication());
    CHECK(explicit_shell_controls());
    CHECK(local_authored_region_fallback());
    CHECK(insertion_with_zero_and_empty_owners());
    CHECK(paragraph_break_cases());
    CHECK(paragraph_break_history());
    CHECK(component_plans_have_no_break_proof());
    CHECK(selected_deletion_publication());
    CHECK(generic_replacement_has_no_deletion_proof());
    CHECK(certificate_failure(LITRYN_EDITOR_ACTION_INSERT_LITERAL, 1));
    CHECK(certificate_failure(LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, 1));
    CHECK(insertion_history(false));
    CHECK(insertion_history(true));
    CHECK(deletion_placement_neighbors());
    CHECK(incremental_cases());
    const size_t deletion_sizes[] = {100, 1000, 10000};
    for (size_t i = 0; i < 3; ++i)
    {
        for (size_t direction = 0; direction < 2; ++direction)
        {
            const litryn_editor_action_kind kind = direction == 0
                                                       ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                                       : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            CHECK(incremental_operation_case(deletion_sizes[i], deletion_sizes[i] / 2, "", true,
                                             kind));
            CHECK(incremental_operation_case(200, direction, "", true, kind));
        }
    }
    CHECK(certificate_failure(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 2));
    CHECK(certificate_failure(LITRYN_EDITOR_ACTION_DELETE_FORWARD, 1));
    CHECK(
        incremental_failure_case_body(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 3, "a*x*b\n\n", false));
    CHECK(
        incremental_failure_case_body(LITRYN_EDITOR_ACTION_DELETE_FORWARD, 2, "a*x*b\n\n", false));
    CHECK(incremental_failure_sweep(LITRYN_EDITOR_ACTION_DELETE_BACKWARD, 2));
    CHECK(incremental_failure_sweep(LITRYN_EDITOR_ACTION_DELETE_FORWARD, 1));
    CHECK(incremental_failure_sweep(LITRYN_EDITOR_ACTION_INSERT_LITERAL, 1));
    CHECK(incremental_failure_sweep(LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, 1));
    CHECK(fixture_classes());
    CHECK(guards_and_locators());
    CHECK(retired_locator_membership());
    CHECK(failure_sweeps(false) && failure_sweeps(true));
    CHECK(slices_and_pages());
    CHECK(varied_preparations());
    CHECK(zero_owners_at_boundary());
    return true;
}

static bool negative_control(void)
{
    fixture f;
    CHECK(build(&f, "a.\n\nb.\n", 7, true, false));
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement m;
    CHECK(prepare(&f, litryn_allocator_system(), &prepared, &m));
    CHECK(litryn_editor_view_test_adjust_width(prepared, true) == LITRYN_OK);
    const litryn_result status = litryn_editor_view_persistent_check(prepared);
    litryn_editor_view_destroy(prepared);
    destroy(&f);
    CHECK(status == LITRYN_OK); /* Deliberately fails if corruption is detected. */
    return true;
}

#include "deletion_publication_witness.h"

static bool mapped_word_range(const fixture *current, const litryn_editor_view *view,
                              litryn_authored_edit_post_selection post)
{
    litryn_editor_selection_range range;
    litryn_editor_selection_disposition disposition;
    litryn_editor_selection_reason reason;
    litryn_editor_selection_measurement work;
    CHECK(litryn_editor_selection_map_range(view, current->authored, current->source,
                                            litryn_source_length(current->source), post,
                                            &disposition, &reason, &range, &work) == LITRYN_OK);
    CHECK(disposition == LITRYN_EDITOR_SELECTION_MAPPED && reason == LITRYN_EDITOR_SELECTION_NONE);
    CHECK(range.selection.start == post.start && range.selection.length == post.length);
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_editor_selection_endpoint e = range.endpoints[i];
        CHECK(e.view == view && e.result == current->authored &&
              e.source_identity == current->source && e.source.revision == post.revision &&
              e.source.source_id.value == post.source_id.value &&
              e.source.position == post.start + (i == 0 ? 0 : post.length) &&
              e.source.affinity == (i == 0 ? post.start_affinity : post.end_affinity));
        CHECK(work.endpoints[i].caret_maps_built == 0 && work.endpoints[i].query.queries == 1 &&
              work.endpoints[i].query.allocation_calls == 0);
    }
    CHECK(range.endpoints[0].target.index == range.endpoints[1].target.index &&
          range.endpoints[1].target.display_byte_offset -
                  range.endpoints[0].target.display_byte_offset ==
              post.length);
    unsigned char display[512];
    unsigned char source[512];
    size_t written;
    CHECK(post.length <= sizeof(source));
    CHECK(litryn_editor_view_copy_run_text(view, range.endpoints[0].target.index, current->source,
                                           post.source_id, post.revision,
                                           litryn_source_length(current->source), display,
                                           sizeof(display), &written, NULL) == LITRYN_OK);
    CHECK(range.endpoints[1].target.display_byte_offset <= written);
    CHECK(litryn_source_copy(current->source, post.revision, post.start, post.length, source) ==
          LITRYN_OK);
    CHECK(memcmp(display + range.endpoints[0].target.display_byte_offset, source, post.length) ==
          0);
    return true;
}

/* Independent expectations, deliberately separate from the production descriptor. */
static const struct
{
    litryn_authored_wrapper_kind kind;
    const char *opening;
    litryn_authored_kind authored;
    litryn_syntax_kind syntax;
} wrapper_cases[] = {
    {LITRYN_AUTHORED_WRAPPER_STRONG, "\\strong{", LITRYN_AUTHORED_STRONG, LITRYN_SYNTAX_STRONG},
    {LITRYN_AUTHORED_WRAPPER_EMPHASIS, "\\emph{", LITRYN_AUTHORED_EMPHASIS, LITRYN_SYNTAX_EMPHASIS},
    {LITRYN_AUTHORED_WRAPPER_STRIKE, "\\strike{", LITRYN_AUTHORED_STRIKE, LITRYN_SYNTAX_STRIKE},
    {LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT, "^{", LITRYN_AUTHORED_SUPERSCRIPT,
     LITRYN_SYNTAX_SUPERSCRIPT},
    {LITRYN_AUTHORED_WRAPPER_SUBSCRIPT, "_{", LITRYN_AUTHORED_SUBSCRIPT, LITRYN_SYNTAX_SUBSCRIPT}};

static void wrapper_spelling(char *out, size_t capacity, const char *template, size_t kind)
{
    size_t used = 0;
    while (*template != '\0')
    {
        const bool marker = strncmp(template, "\\strong{", 8) == 0;
        const size_t n = marker ? strlen(wrapper_cases[kind].opening) : 1;
        if (n >= capacity - used)
            abort();
        memcpy(out + used, marker ? wrapper_cases[kind].opening : template, n);
        used += n;
        template += marker ? 8 : 1;
    }
    out[used] = '\0';
}

static bool wrapper_case(size_t kind, const char *before_template, const char *after_template,
                         const char *word, litryn_authored_edit_wrapper_state state,
                         bool fragmented, bool local)
{
    char before[2048];
    char after[2048];
    wrapper_spelling(before, sizeof(before), before_template, kind);
    wrapper_spelling(after, sizeof(after), after_template, kind);
    const size_t opening = strlen(wrapper_cases[kind].opening);
    fixture f;
    CHECK(build(&f, before, strlen(before), true, fragmented));
    test_allocator_state authored_failure = {0};
    if (fragmented)
    {
        litryn_editor_view_destroy(f.full);
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.authored);
        CHECK(litryn_authored_update_initialize(test_allocator_make(&authored_failure), f.source,
                                                f.syntax, (litryn_source_id){SOURCE_ID},
                                                &f.authored, &f.sidecar, NULL) == LITRYN_OK);
        const litryn_editor_view_request initial = request(&f);
        CHECK(litryn_editor_view_create(litryn_allocator_system(), &initial, &f.full) == LITRYN_OK);
    }

    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    test_allocator_state failure = {0};
    const litryn_allocator view_allocator = test_allocator_make(&failure);
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, view_allocator, &old, &prep));
    const size_t start = (size_t)(strstr(before, word) - before);
    const size_t length = strlen(word);
    const size_t expected_start = (size_t)(strstr(after, word) - after);
    litryn_authored_handle text = litryn_authored_handle_null();
    for (size_t i = 0; i < litryn_editor_view_run_count(f.full); ++i)
    {
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(f.full, i, &run) == LITRYN_OK);
        if (start >= run.fragment.origin.start &&
            start < run.fragment.origin.start + run.fragment.origin.length)
            text = run.text;
    }
    const litryn_u64 revision = litryn_source_revision(f.source);
    litryn_authored_inline_format_request r = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = revision,
        .expected_length = litryn_source_length(f.source),
        .text = text,
        .selection = {.start = start,
                      .length = length,
                      .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        .state = state};
    litryn_authored_text_edit_plan *edit = NULL;
    litryn_authored_edit_disposition d;
    litryn_authored_edit_capability cap;
    CHECK(test_inline_format_plan_create(litryn_allocator_system(), wrapper_cases[kind].kind, &r,
                                         &edit, &d, &cap, NULL) == LITRYN_OK);
    const bool noop = strcmp(before, after) == 0;
    CHECK(d == (noop ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED));
    litryn_authored_edit_post_selection post;
    CHECK(litryn_authored_text_edit_plan_post_selection(edit, &post) == LITRYN_OK);
    CHECK(post.start == expected_start && post.length == length &&
          post.revision == revision + (noop ? 0u : 1u) &&
          post.start_affinity == r.selection.start_affinity &&
          post.end_affinity == r.selection.end_affinity);
    litryn_authored_edit_caret collapsed;
    CHECK(litryn_authored_text_edit_plan_caret(edit, &collapsed) == LITRYN_ERROR_INVALID_ARGUMENT);
    bool changed = true;
    if (noop)
    {
        CHECK(litryn_authored_text_edit_plan_edit_count(edit) == 0);
        CHECK(litryn_authored_text_edit_plan_apply(edit, f.source, &changed) == LITRYN_OK &&
              !changed);
        CHECK(litryn_source_revision(f.source) == revision);
        CHECK(mapped_word_range(&f, old, post));
        CHECK(mapped_word_range(&f, f.full, post));
        litryn_authored_text_edit_plan_destroy(edit);
        litryn_editor_view_destroy(old);
        destroy(&f);
        return true;
    }
    litryn_text_transition t;
    CHECK(litryn_authored_text_edit_plan_transition(edit, &t) == LITRYN_OK && t.count == 2);
    const bool on = state == LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    const litryn_text_change expected[2] = {
        {on ? start : start - opening, on ? 0 : opening, on ? opening : 0},
        {start + length, on ? 0 : 1, on ? 1 : 0}};
    const char *payloads[] = {on ? wrapper_cases[kind].opening : "", on ? "}" : ""};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_source_edit emitted;
        CHECK(litryn_authored_text_edit_plan_edit(edit, i, &emitted) == LITRYN_OK);
        CHECK(t.changes[i].old_start == expected[i].old_start &&
              t.changes[i].old_length == expected[i].old_length &&
              t.changes[i].new_length == expected[i].new_length &&
              emitted.start == expected[i].old_start &&
              emitted.delete_length == expected[i].old_length &&
              emitted.insert_length == strlen(payloads[i]));
        CHECK(emitted.insert_length == 0 ||
              memcmp(emitted.insert, payloads[i], emitted.insert_length) == 0);
    }
    CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_apply(edit, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_source_revision(f.source) == revision + 1 &&
          litryn_source_length(f.source) == strlen(after));
    char *bytes = malloc(strlen(after));
    CHECK(bytes != NULL &&
          litryn_source_copy(f.source, revision + 1, 0, strlen(after), bytes) == LITRYN_OK);
    CHECK(memcmp(bytes, after, strlen(after)) == 0);
    free(bytes);
    bool present = false;
    litryn_authored_wrapper_proof proof;
    size_t inspected;
    size_t spans;
    CHECK(litryn_authored_text_edit_plan_wrapper_proof(edit, f.authored, f.source, &t, &present,
                                                       &proof, &inspected, &spans) == LITRYN_OK &&
          present);
    CHECK(inspected == (on ? opening + 1 : 0u));
    litryn_text_change wrong_changes[3] = {t.changes[0], t.changes[1], {0}};
    for (size_t fault = 0; fault < 7; ++fault)
    {
        litryn_text_transition wrong = t;
        wrong.changes = wrong_changes;
        if (fault == 0)
            wrong.count = 1;
        if (fault == 1)
            wrong.count = 3;
        if (fault == 2)
        {
            wrong_changes[0] = t.changes[1];
            wrong_changes[1] = t.changes[0];
        }
        if (fault == 3)
            ++wrong_changes[1].new_length;
        if (fault == 4)
            ++wrong.new_revision;
        if (fault == 5)
            ++wrong.old_length;
        present = false;
        CHECK(litryn_authored_text_edit_plan_wrapper_proof(
                  edit, f.authored, fault == 6 ? NULL : f.source, &wrong, &present, &proof,
                  &inspected, &spans) == LITRYN_ERROR_INVALID_ARGUMENT &&
              !present);
        wrong_changes[0] = t.changes[0];
        wrong_changes[1] = t.changes[1];
    }
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &t, &evidence) ==
          LITRYN_OK);
    publication p = {0};
    litryn_authored_update_measurement am;
    const size_t update_attempts = authored_failure.attempts;
    litryn_authored_update_plan *update = NULL;
    CHECK(litryn_authored_update_plan_create(f.authored, f.sidecar, f.source, f.syntax,
                                             (litryn_source_id){SOURCE_ID}, &t, evidence,
                                             &update) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_lower(update) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_publish(update, &p.result, &p.sidecar) == LITRYN_OK);
    am = litryn_authored_update_plan_measure(update);
    CHECK(litryn_authored_update_plan_certify_presentation(update, NULL, &p.certificate,
                                                           &p.certificate_work) == LITRYN_OK &&
          p.certificate == NULL &&
          p.certificate_work.reason == LITRYN_AUTHORED_PRESENTATION_COMMAND);
    CHECK(litryn_authored_update_plan_certify_presentation(update, edit, &p.certificate,
                                                           &p.certificate_work) == LITRYN_OK);
    litryn_authored_update_plan_destroy(update);
    if (fragmented)
    {
        const size_t attempts = authored_failure.attempts - update_attempts;
        const size_t live = authored_failure.live_count;
        for (size_t i = 1; i <= attempts; ++i)
        {
            authored_failure.fail_on_attempt = authored_failure.attempts + i;
            publication rejected = {0};
            litryn_authored_update_measurement untouched = {.full_lower_calls = 12345};
            const litryn_result failed = litryn_authored_update_with_presentation(
                f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &t,
                evidence, edit, &rejected.result, &rejected.sidecar, &rejected.certificate,
                &untouched, &rejected.certificate_work);
            if (failed == LITRYN_OK)
            {
                authored_failure.fail_on_attempt = 0;
                destroy_publication(&rejected);
                CHECK(authored_failure.live_count == live);
                break; /* Reused allocator pools can reduce later allocation counts. */
            }
            CHECK(failed == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(rejected.result == NULL && rejected.sidecar == NULL &&
                  rejected.certificate == NULL && untouched.full_lower_calls == 12345 &&
                  authored_failure.live_count == live);
            authored_failure.fail_on_attempt = 0;
            CHECK(litryn_source_revision(f.source) == revision + 1);
            CHECK(litryn_authored_update_with_presentation(
                      f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &t,
                      evidence, edit, &rejected.result, &rejected.sidecar, &rejected.certificate,
                      &untouched, &rejected.certificate_work) == LITRYN_OK);
            destroy_publication(&rejected);
            CHECK(authored_failure.live_count == live &&
                  litryn_authored_result_check(f.authored) == LITRYN_OK);
        }
        /* A committed edit is recoverable from current source without old reuse evidence. */
        litryn_authored_result *recovered = NULL;
        CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &recovered) == LITRYN_OK);
        bool equal;
        CHECK(litryn_authored_result_equal(recovered, p.result, &equal) == LITRYN_OK && equal);
        litryn_authored_result_destroy(recovered);
    }

    CHECK(!evidence->full_fallback && am.reason == LITRYN_AUTHORED_UPDATE_LOCAL &&
          am.full_lower_calls == 0 && am.reusable_initializations == 0);
    if (!local)
    {
        CHECK(am.old_children == 2 && am.new_children == 2 && p.certificate == NULL &&
              p.certificate_work.reason == LITRYN_AUTHORED_PRESENTATION_REGION);
        fixture current = {
            .source = f.source, .syntax = f.syntax, .tokens = f.tokens, .authored = p.result};
        const litryn_editor_view_request cr = request(&current);
        CHECK(litryn_editor_view_create(litryn_allocator_system(), &cr, &next) == LITRYN_OK);
        CHECK(mapped_word_range(&current, next, post));
        CHECK(independent_publication_oracle(
            &current, next,
            (litryn_authored_edit_caret){.source_id = post.source_id,
                                         .revision = post.revision,
                                         .position = post.start + post.length,
                                         .affinity = post.end_affinity},
            SIZE_MAX));
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_text_edit_plan_destroy(edit);
        litryn_editor_view_destroy(next);
        litryn_editor_view_destroy(old);
        destroy_publication(&p);
        destroy(&f);
        return true;
    }
    CHECK(am.old_children == 1 && am.new_children == 1);
    CHECK(p.certificate_work.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED &&
          p.certificate != NULL);
    litryn_authored_presentation_facts facts;
    CHECK(litryn_authored_presentation_certificate_read(p.certificate, f.authored, p.result,
                                                        (litryn_source_id){SOURCE_ID},
                                                        &facts) == LITRYN_OK &&
          facts.operation == LITRYN_AUTHORED_PRESENTATION_SET_WRAPPER);
    CHECK(facts.wrapper.kind == wrapper_cases[kind].kind && facts.old_count == 1 &&
          facts.new_count == 1 && facts.wrapper.post.start == post.start &&
          facts.wrapper.post.length == post.length);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_text_edit_plan_destroy(edit); /* Certificate owns both changes and payload. */
    fixture current = {
        .source = f.source, .syntax = f.syntax, .tokens = f.tokens, .authored = p.result};
    const litryn_editor_view_request cr = request(&current);
    litryn_editor_view_update_measurement vm;
    for (size_t fault = 0; fault < 15u; ++fault)
    {
        if (fault == 11 && !on)
            continue;
        CHECK(litryn_authored_presentation_test_wrapper(p.certificate, fault) == LITRYN_OK);
        litryn_editor_view *sentinel = (litryn_editor_view *)(uintptr_t)1;
        litryn_editor_view_update_measurement untouched = {.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(view_allocator, old, &cr, p.certificate,
                                                   &sentinel,
                                                   &untouched) == LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == (litryn_editor_view *)(uintptr_t)1 && untouched.allocated_bytes == 12345);
        CHECK(litryn_authored_presentation_test_wrapper(p.certificate, fault) == LITRYN_OK);
    }
    for (size_t field = 0; field < 2; ++field)
    {
        CHECK((field == 0
                   ? litryn_authored_presentation_test_body(p.certificate, false)
                   : litryn_authored_presentation_test_gap(p.certificate, false)) == LITRYN_OK);
        litryn_editor_view *sentinel = (litryn_editor_view *)(uintptr_t)1;
        litryn_editor_view_update_measurement untouched = {.allocated_bytes = 12345};
        CHECK(litryn_editor_view_update_persistent(view_allocator, old, &cr, p.certificate,
                                                   &sentinel,
                                                   &untouched) == LITRYN_ERROR_INVALID_ARGUMENT &&
              sentinel == (litryn_editor_view *)(uintptr_t)1 && untouched.allocated_bytes == 12345);
        CHECK((field == 0
                   ? litryn_authored_presentation_test_body(p.certificate, true)
                   : litryn_authored_presentation_test_gap(p.certificate, true)) == LITRYN_OK);
    }
    CHECK(litryn_editor_view_update_persistent(view_allocator, old, &cr, p.certificate, &next,
                                               &vm) == LITRYN_OK);
    CHECK(vm.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && vm.owners_rebuilt == 1 &&
          vm.profile_projections_attempted == 1 && vm.payload_pages_allocated == 1);
    if (fragmented)
    {
        const size_t live = failure.live_count;
        for (size_t i = 1; i <= vm.allocation_calls + vm.retained_calls; ++i)
        {
            const bool allocation = i <= vm.allocation_calls;
            if (allocation)
                failure.fail_on_attempt = failure.attempts + i;
            else
                litryn_editor_view_test_fail_retain(old, i - vm.allocation_calls);
            litryn_editor_view *attempt = (litryn_editor_view *)(uintptr_t)1;
            litryn_editor_view_update_measurement unchanged = {.allocated_bytes = 12345};
            CHECK(litryn_editor_view_update_persistent(view_allocator, old, &cr, p.certificate,
                                                       &attempt, &unchanged) ==
                  (allocation ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_LIMIT));
            CHECK(attempt == (litryn_editor_view *)(uintptr_t)1 &&
                  unchanged.allocated_bytes == 12345 && failure.live_count == live);
            failure.fail_on_attempt = 0;
            litryn_editor_view_test_fail_retain(old, 0);
            CHECK(litryn_editor_view_update_persistent(view_allocator, old, &cr, p.certificate,
                                                       &attempt, &unchanged) == LITRYN_OK);
            litryn_editor_view_destroy(attempt);
            CHECK(litryn_editor_view_persistent_check(old) == LITRYN_OK &&
                  failure.live_count == live);
        }
    }
    litryn_editor_view_sharing_audit sharing;
    CHECK(litryn_editor_view_test_sharing(old, next, &sharing) == LITRYN_OK &&
          sharing.shared_owners == prep.owners_enumerated - 1);
    CHECK(litryn_editor_view_block_count(old) == litryn_editor_view_block_count(next));
    bool selected_mark = false;
    size_t selected_run_start = SIZE_MAX;
    for (size_t i = 0; i < litryn_editor_view_run_count(next); ++i)
    {
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(next, i, &run) == LITRYN_OK);
        if (run.fragment.origin.start <= post.start &&
            post.start < run.fragment.origin.start + run.fragment.origin.length)
        {
            /* A prose script has no run mark: its wrapper is its syntax alone. */
            const bool script = kind > 2;
            litryn_authored_profile_mark mark = kind == 0   ? run.strong
                                                : kind == 1 ? run.emphasis
                                                            : run.strike;
            if (script)
            {
                mark = (litryn_authored_profile_mark){
                    .value = on ? LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                : LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED,
                    .has_supplier = on,
                    .origin = {.start = post.start - opening, .length = opening + post.length + 1}};
                CHECK(run.strike.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED);
            }
            CHECK(mark.value == (on ? LITRYN_AUTHORED_PROFILE_MARK_TRUE
                                    : LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
            CHECK(mark.has_supplier == on);
            CHECK((kind == 0 || run.strong.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED) &&
                  (kind == 1 || run.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED) &&
                  (kind == 2 || run.strike.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED));
            if (on)
            {
                litryn_authored_node_info supplier;
                CHECK(script || (litryn_authored_result_node(p.result, mark.supplier, &supplier) ==
                                     LITRYN_OK &&
                                 supplier.kind == wrapper_cases[kind].authored));
                CHECK(mark.origin.source_entry == 0 && mark.origin.start == post.start - opening &&
                      mark.origin.length == opening + post.length + 1);
                bool found_syntax = false;
                for (size_t n = 0; n < litryn_syntax_tree_node_count(f.syntax); ++n)
                {
                    litryn_syntax_node_info node;
                    CHECK(litryn_syntax_tree_node(f.syntax, n, &node) == LITRYN_OK);
                    if (node.start == mark.origin.start && node.kind == wrapper_cases[kind].syntax)
                    {
                        CHECK(node.length == mark.origin.length && node.flags == 0);
                        found_syntax = true;
                    }
                }
                CHECK(found_syntax);
            }
            selected_mark = true;
            selected_run_start = run.fragment.origin.start;
        }
    }
    CHECK(selected_mark);
    if (strstr(before, "Some ") != NULL)
    {
        litryn_authored_node_info paragraph;
        CHECK(litryn_authored_result_node(p.result, facts.replacement[0].owner, &paragraph) ==
              LITRYN_OK);
        CHECK(paragraph.kind == LITRYN_AUTHORED_PARAGRAPH &&
              paragraph.child_count == (on ? 3u : 1u));
        litryn_editor_view_block block;
        bool found = false;
        for (size_t b = 0; b < litryn_editor_view_block_count(next); ++b)
        {
            CHECK(litryn_editor_view_block_at(next, b, &block) == LITRYN_OK);
            if (litryn_authored_handle_equal(block.owner, facts.replacement[0].owner))
            {
                CHECK(!found && block.run_count == (on ? 3u : 1u));
                found = true;
            }
        }
        CHECK(found);
    }

    const litryn_authored_edit_caret endpoints[] = {
        {post.source_id, post.revision, post.start, post.start_affinity},
        {post.source_id, post.revision, post.start + post.length, post.end_affinity}};
    CHECK(independent_publication_oracle(&current, next, endpoints[1], sharing.height));
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &cr, &current.full) == LITRYN_OK);
    CHECK(check_relocation(&current, next, endpoints[1], sharing.height));
    CHECK(audit_equal(&f, old));
    CHECK(litryn_source_compact(f.source, post.revision) == LITRYN_OK);
    litryn_editor_caret_location_disposition location;
    litryn_editor_caret_location_reason reason;
    litryn_editor_visual_target target;
    CHECK(litryn_editor_caret_locate_source(
              litryn_allocator_system(), next, f.source, post.source_id, post.revision,
              strlen(after), endpoints[0], &location, &reason, &target, NULL) == LITRYN_OK);
    litryn_editor_caret_location_disposition full_location;
    litryn_editor_caret_location_reason full_reason;
    litryn_editor_visual_target full_target;
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), current.full, f.source,
                                            post.source_id, post.revision, strlen(after),
                                            endpoints[0], &full_location, &full_reason,
                                            &full_target, NULL) == LITRYN_OK);
    CHECK(full_location == location && full_reason == reason);
    CHECK(mapped_word_range(&current, next, post));
    CHECK(mapped_word_range(&current, current.full, post));
    /* The canonical collapsed API deliberately retains its interior BEFORE_NEXT miss. */
    const bool start_supported = post.start == selected_run_start;
    CHECK(location == (start_supported ? LITRYN_EDITOR_CARET_LOCATION_FOUND
                                       : LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND));
    if (start_supported)
        CHECK(check_relocation(&current, next, endpoints[0], sharing.height));

    litryn_editor_view_destroy(current.full);
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(old);
    destroy_publication(&p);
    destroy(&f);
    CHECK(failure.live_count == 0 && !failure.metadata_error && authored_failure.live_count == 0 &&
          !authored_failure.metadata_error);
    return true;
}

static bool wrapper_history(size_t kind, bool configured_root, bool fallback_first)
{
    fixture f;
    const char *source = configured_root ? "\\document\n\nBefore.\n\nword last.\n\nTail.\n \n"
                                         : "Before.\n\nword last.\n\nTail.\n";
    CHECK(build(&f, source, strlen(source), true, false));
    litryn_editor_view *view = NULL;
    litryn_editor_view_preparation_measurement prep;
    CHECK(prepare(&f, litryn_allocator_system(), &view, &prep));
    size_t start = (size_t)(strstr(source, fallback_first ? "word" : "last") - source);
    size_t step = 0;
    while (step < 3)
    {
        litryn_authored_handle text = litryn_authored_handle_null();
        for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
        {
            litryn_editor_view_run run;
            CHECK(litryn_editor_view_run_at(view, i, &run) == LITRYN_OK);
            if (run.fragment.origin.start <= start &&
                start < run.fragment.origin.start + run.fragment.origin.length)
                text = run.text;
        }
        litryn_authored_inline_format_request r = {
            .source = f.source,
            .syntax = f.syntax,
            .result = f.authored,
            .source_id = {SOURCE_ID},
            .expected_revision = litryn_source_revision(f.source),
            .expected_length = litryn_source_length(f.source),
            .text = text,
            .selection = {.start = start,
                          .length = 4,
                          .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
            .state =
                step == 1 ? LITRYN_AUTHORED_EDIT_WRAPPER_OFF : LITRYN_AUTHORED_EDIT_WRAPPER_ON};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(test_inline_format_plan_create(litryn_allocator_system(), wrapper_cases[kind].kind,
                                             &r, &plan, &disposition, &capability,
                                             NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        litryn_text_transition transition;
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        publication p = {0};
        litryn_authored_update_measurement am;
        CHECK(litryn_authored_update_with_presentation(
                  f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID},
                  &transition, evidence, plan, &p.result, &p.sidecar, &p.certificate, &am,
                  &p.certificate_work) == LITRYN_OK);
        fixture current = {
            .source = f.source, .syntax = f.syntax, .tokens = f.tokens, .authored = p.result};
        const litryn_editor_view_request cr = request(&current);
        litryn_editor_view *next = NULL;
        if (fallback_first)
        {
            CHECK(p.certificate == NULL &&
                  p.certificate_work.reason == LITRYN_AUTHORED_PRESENTATION_REGION);
            litryn_editor_view *flat = NULL;
            CHECK(litryn_editor_view_create(litryn_allocator_system(), &cr, &flat) == LITRYN_OK);
            CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), flat, &cr, &next,
                                                        &prep) == LITRYN_OK);
            litryn_editor_view_destroy(flat);
        }
        else
        {
            litryn_editor_view_update_measurement vm;
            CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), view, &cr,
                                                       p.certificate, &next, &vm) == LITRYN_OK &&
                  vm.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE);
        }
        CHECK(mapped_word_range(&current, next, post));
        CHECK(independent_publication_oracle(
            &current, next,
            (litryn_authored_edit_caret){.source_id = post.source_id,
                                         .revision = post.revision,
                                         .position = post.start + post.length,
                                         .affinity = post.end_affinity},
            prep.directory_height + 4));
        litryn_editor_view_destroy(view);
        litryn_editor_view_destroy(f.full);
        f.full = NULL;
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.authored);
        f.authored = p.result;
        f.sidecar = p.sidecar;
        view = next;
        litryn_authored_presentation_certificate_destroy(p.certificate);
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_text_edit_plan_destroy(plan);
        start = post.start;
        if (fallback_first)
        {
            /* Reacquire the second word in the current source after fallback. */
            char current_bytes[256] = {0};
            CHECK(litryn_source_length(f.source) < sizeof(current_bytes));
            CHECK(litryn_source_copy(f.source, post.revision, 0, litryn_source_length(f.source),
                                     current_bytes) == LITRYN_OK);
            const char *word = strstr(current_bytes, "last");
            CHECK(word != NULL);
            start = (size_t)(word - current_bytes);
            fallback_first = false;
        }
        else
            ++step;
    }
    publication p = {0};
    CHECK(publish_literal(&f, view, litryn_editor_view_run_count(view) - 1, "X", &p, NULL));
    fixture current = {
        .source = f.source, .syntax = f.syntax, .tokens = f.tokens, .authored = p.result};
    const litryn_editor_view_request cr = request(&current);
    litryn_editor_view *next = NULL;
    litryn_editor_view_update_measurement vm;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), view, &cr, p.certificate,
                                               &next, &vm) == LITRYN_OK &&
          vm.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE);
    CHECK(independent_publication_oracle(&current, next, p.post, prep.directory_height + 6));
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(view);
    destroy_publication(&p);
    destroy(&f);
    return true;
}

static bool wrapper_payload_association(size_t kind)
{
    fixture f;
    CHECK(build(&f, "Some word.\n", 11, true, false));
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_run_at(f.full, 0, &run) == LITRYN_OK);
    const litryn_authored_inline_format_request r = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 11,
        .text = run.text,
        .selection = {.start = 5,
                      .length = 4,
                      .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        .state = LITRYN_AUTHORED_EDIT_WRAPPER_ON};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_inline_format_plan_create(litryn_allocator_system(), wrapper_cases[kind].kind, &r,
                                         &plan, &disposition, &capability, NULL) == LITRYN_OK &&
          disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_source_edit edits[2];
    for (size_t i = 0; i < 2; ++i)
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edits[i]) == LITRYN_OK);
    litryn_text_transition transition;
    CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) == LITRYN_OK);
    litryn_source *other = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "Some word.\n", 11, &other) == LITRYN_OK);
    CHECK(litryn_source_apply(other, 1, edits, 2) == LITRYN_OK);
    bool present = false;
    litryn_authored_wrapper_proof proof;
    size_t bytes = 123;
    size_t spans = 456;
    CHECK(litryn_authored_text_edit_plan_wrapper_proof(plan, f.authored, other, &transition,
                                                       &present, &proof, &bytes,
                                                       &spans) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !present && bytes == 123 && spans == 456);
    /* Same object/length/revision/change widths, but different committed payload. */
    edits[0].insert = kind == 0 ? "\\Strong{" : kind == 1 ? "\\Emph{" : "\\Strike{";
    CHECK(litryn_source_apply(f.source, 1, edits, 2) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_wrapper_proof(plan, f.authored, f.source, &transition,
                                                       &present, &proof, &bytes,
                                                       &spans) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !present && bytes == 123 && spans == 456);
    litryn_source_destroy(other);
    litryn_authored_text_edit_plan_destroy(plan);
    destroy(&f);
    return true;
}

static bool wrapper_publication(void)
{
    const struct
    {
        const char *before, *after, *word;
        bool on;
    } rows[] = {
        {"Some important text.\n\na\\space{}\\space{}b\n",
         "Some \\strong{important} text.\n\na\\space{}\\space{}b\n", "important", true},
        {"Some important text.\n\nTail.\n", "Some \\strong{important} text.\n\nTail.\n",
         "important", true},
        {"Some \\strong{important} text.\n\nTail.\n", "Some important text.\n\nTail.\n",
         "important", false},
        {"\\strong{café} ok\r\n\r\n= Heading\r\n", "café ok\r\n\r\n= Heading\r\n", "café", false},
        {"\\strong{á} end\r\rTail.\r", "á end\r\rTail.\r", "á", false},
        {"word", "\\strong{word}", "word", true},
        {"\\strong{word}", "word", "word", false},
        {"Before.\n\nword!\n\n= Heading\n\nTail.\n",
         "Before.\n\n\\strong{word}!\n\n= Heading\n\nTail.\n", "word", true},
        {"Before.\n\nlast word\n", "Before.\n\nlast \\strong{word}\n", "word", true},
        {"\\strong{1}. item\n\nTail.\n", "1. item\n\nTail.\n", "1", false},
        {"café ok\r\n\r\n= Heading\r\n", "\\strong{café} ok\r\n\r\n= Heading\r\n", "café", true},
        {"á end\r\rTail.\r", "\\strong{á} end\r\rTail.\r", "á", true},
        {"\\* word and \\emph{other} \\strike{last}\n\nTail.\n",
         "\\* \\strong{word} and \\emph{other} \\strike{last}\n\nTail.\n", "word", true},
        {"\\strong{1}.\titem\r\n\r\nTail.\r\n", "1.\titem\r\n\r\nTail.\r\n", "1", false},
        {"\\strong{12}\\. item\n\nTail.\n", "12\\. item\n\nTail.\n", "12", false},
        {"\\strong{12}.\\emph{next} tail\n\nTail.\n", "12.\\emph{next} tail\n\nTail.\n", "12",
         false},
        {"\\strong{12}\\emph{. }tail\n\nTail.\n", "12\\emph{. }tail\n\nTail.\n", "12", false},
        {"\\strong{12}.\n\nTail.\n", "12.\n\nTail.\n", "12", false},
        {"\\strong{word}\\}\\emph{other} tail\n\nTail.\n", "word\\}\\emph{other} tail\n\nTail.\n",
         "word", false},
        {"\\strong{12}.", "12.", "12", false},
        {"\\emph{x}\\strong{1}. item\n\nTail.\n", "\\emph{x}1. item\n\nTail.\n", "1", false},
        {"word\n", "word\n", "word", false},
        {"\\strong{word}\n", "\\strong{word}\n", "word", true}};

    for (size_t kind = 0; kind < sizeof(wrapper_cases) / sizeof(wrapper_cases[0]); ++kind)
    {
        for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
        {
            for (size_t body = 0; body < 2; ++body)
            {
                char before[1024];
                char after[1024];
                snprintf(before, sizeof(before), body ? "\\document\n\n%s\n \n" : "%s",
                         rows[i].before);
                snprintf(after, sizeof(after), body ? "\\document\n\n%s\n \n" : "%s",
                         rows[i].after);
                CHECK(wrapper_case(kind, before, after, rows[i].word,
                                   rows[i].on ? LITRYN_AUTHORED_EDIT_WRAPPER_ON
                                              : LITRYN_AUTHORED_EDIT_WRAPPER_OFF,
                                   i % 2 != 0, strstr(rows[i].before, "Before.\n\nword!") == NULL));
            }
        }
        CHECK(wrapper_case(kind, "\\document\nSome word. ", "\\document\nSome \\strong{word}. ",
                           "word", LITRYN_AUTHORED_EDIT_WRAPPER_ON, false, true));
        CHECK(wrapper_case(kind, "\\document\nSome \\strong{word}. ", "\\document\nSome word. ",
                           "word", LITRYN_AUTHORED_EDIT_WRAPPER_OFF, false, true));
        CHECK(wrapper_payload_association(kind));
        CHECK(wrapper_history(kind, false, false));
        CHECK(wrapper_history(kind, true, false));
        CHECK(wrapper_history(kind, false, true));
        CHECK(wrapper_history(kind, true, true));
    }
    return true;
}

#include "test_paragraph_publication.h"

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--paragraph-publication") == 0)
        return paragraph_publication() ? EXIT_SUCCESS : EXIT_FAILURE;

    if (argc == 2 && strcmp(argv[1], "--wrapper-publication") == 0)
        return wrapper_publication() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--deletion-publication-negative-control") == 0)
    {
        deletion_wrong_affinity_control = true;
        return deletion_publication_row("ascii", "abc", "ac", 1, 2, true, true) ? EXIT_SUCCESS
                                                                                : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--deletion-publication-conservative") == 0)
    {
        deletion_conservative_parser = true;
        return deletion_publication_witness() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--selected-deletion-publication") == 0)
        return selected_deletion_publication() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--deletion-publication-witness") == 0)
    {
        return deletion_publication_witness() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
    {
        return negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    return argc == 1 && paragraph_publication() && wrapper_publication() && all_tests()
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
