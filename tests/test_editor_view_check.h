#ifndef LITRYN_TEST_EDITOR_VIEW_CHECK_H
#define LITRYN_TEST_EDITOR_VIEW_CHECK_H

#include "editor_view.h"
#include "test.h"
#include <string.h>

static bool view_origins_equal(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length &&
           a.role == b.role && a.occurrence == b.occurrence;
}

static bool view_handles_equal(const litryn_authored_result *a_result, litryn_authored_handle a,
                               const litryn_authored_result *b_result, litryn_authored_handle b)
{
    if (a_result == b_result)
    {
        return litryn_authored_handle_equal(a, b);
    }
    if (!litryn_authored_handle_is_valid(a) || !litryn_authored_handle_is_valid(b))
    {
        return !litryn_authored_handle_is_valid(a) && !litryn_authored_handle_is_valid(b);
    }
    /* Full/reusable results have different dense ordinals. The caller also runs
     * the complete authored structural oracle; presentation associations must
     * name corresponding kind/origin records within those equal results. */
    litryn_authored_node_info ai;
    litryn_authored_node_info bi;
    CHECK(litryn_authored_result_node(a_result, a, &ai) == LITRYN_OK);
    CHECK(litryn_authored_result_node(b_result, b, &bi) == LITRYN_OK);
    CHECK(ai.kind == bi.kind && ai.origin_count == bi.origin_count);
    for (size_t i = 0; i < ai.origin_count; ++i)
    {
        litryn_authored_origin ao;
        litryn_authored_origin bo;
        CHECK(litryn_authored_result_origin(a_result, a, i, &ao) == LITRYN_OK);
        CHECK(litryn_authored_result_origin(b_result, b, i, &bo) == LITRYN_OK);
        CHECK(view_origins_equal(ao, bo));
    }
    return true;
}

static bool view_marks_equal(litryn_authored_profile_mark a, litryn_authored_profile_mark b,
                             const litryn_authored_result *ar, const litryn_authored_result *br)
{
    CHECK(a.value == b.value && a.has_supplier == b.has_supplier &&
          view_handles_equal(ar, a.supplier, br, b.supplier));
    CHECK(!a.has_supplier || view_origins_equal(a.origin, b.origin));
    return true;
}

static bool view_blocks_equal(litryn_editor_view_block a, litryn_editor_view_block b,
                              const litryn_authored_result *ar, const litryn_authored_result *br)
{
    CHECK(a.kind == b.kind && view_handles_equal(ar, a.owner, br, b.owner) &&
          view_handles_equal(ar, a.paragraph, br, b.paragraph) &&
          a.has_whole_origin == b.has_whole_origin &&
          (!a.has_whole_origin || view_origins_equal(a.whole_origin, b.whole_origin)) &&
          a.first_run == b.first_run && a.run_count == b.run_count && a.empty == b.empty &&
          a.has_empty_insertion == b.has_empty_insertion &&
          (!a.has_empty_insertion || view_origins_equal(a.empty_insertion, b.empty_insertion)) &&
          a.unsupported_reason == b.unsupported_reason && a.profile_reason == b.profile_reason &&
          a.first_recovery == b.first_recovery && a.recovery_count == b.recovery_count);
    return true;
}

static bool view_runs_equal(litryn_editor_view_run a, litryn_editor_view_run b,
                            const litryn_authored_result *ar, const litryn_authored_result *br)
{
    CHECK(a.line_prefix == b.line_prefix && a.line_prefix_fragments == b.line_prefix_fragments &&
          a.ordinary_extension == b.ordinary_extension &&
          a.ordinary_fragments == b.ordinary_fragments);
    CHECK(a.suppressed_prefix == b.suppressed_prefix && a.suppressed_suffix == b.suppressed_suffix);
    CHECK(a.block == b.block && view_handles_equal(ar, a.text, br, b.text) &&
          a.fragment_index == b.fragment_index && a.fragment.kind == b.fragment.kind &&
          a.fragment.value == b.fragment.value &&
          view_origins_equal(a.fragment.origin, b.fragment.origin) &&
          a.fragment.has_secondary_origin == b.fragment.has_secondary_origin &&
          (!a.fragment.has_secondary_origin ||
           view_origins_equal(a.fragment.secondary_origin, b.fragment.secondary_origin)) &&
          view_marks_equal(a.strong, b.strong, ar, br) &&
          view_marks_equal(a.emphasis, b.emphasis, ar, br));
    return true;
}

static bool editor_views_equal(const litryn_editor_view *a, const litryn_editor_view *b,
                               const litryn_authored_result *ar, const litryn_authored_result *br,
                               const litryn_source *source, litryn_source_id id)
{
    CHECK(litryn_editor_view_version(a) == litryn_editor_view_version(b) &&
          litryn_editor_view_block_count(a) == litryn_editor_view_block_count(b) &&
          litryn_editor_view_run_count(a) == litryn_editor_view_run_count(b) &&
          litryn_editor_view_recovery_count(a) == litryn_editor_view_recovery_count(b));
    for (size_t i = 0; i < litryn_editor_view_recovery_count(a); ++i)
    {
        litryn_editor_recovery_item av;
        litryn_editor_recovery_item bv;
        CHECK(litryn_editor_view_recovery_at(a, i, &av) == LITRYN_OK);
        CHECK(litryn_editor_view_recovery_at(b, i, &bv) == LITRYN_OK);
        CHECK(av.missing_closer == bv.missing_closer);
        CHECK(av.kind == bv.kind && av.block == bv.block && av.owner_kind == bv.owner_kind &&
              view_handles_equal(ar, av.owner, br, bv.owner) &&
              view_origins_equal(av.origin, bv.origin) && av.has_opener == bv.has_opener &&
              (!av.has_opener || view_origins_equal(av.opener, bv.opener)) &&
              av.has_issue == bv.has_issue);
        CHECK(!av.has_issue ||
              (av.issue.domain == bv.issue.domain && av.issue.code == bv.issue.code &&
               av.issue.has_origin == bv.issue.has_origin &&
               (!av.issue.has_origin || view_origins_equal(av.issue.origin, bv.issue.origin))));
        if (av.kind == LITRYN_EDITOR_RECOVERY_TEXT)
        {
            CHECK(av.fragment.kind == bv.fragment.kind && av.fragment.value == bv.fragment.value &&
                  view_origins_equal(av.fragment.origin, bv.fragment.origin) &&
                  av.fragment.has_secondary_origin == bv.fragment.has_secondary_origin &&
                  (!av.fragment.has_secondary_origin ||
                   view_origins_equal(av.fragment.secondary_origin, bv.fragment.secondary_origin)));
        }
        size_t al;
        size_t bl;
        CHECK(litryn_editor_view_copy_recovery_text(
                  a, i, source, id, litryn_source_revision(source), litryn_source_length(source),
                  NULL, 0, &al) == LITRYN_OK);
        CHECK(litryn_editor_view_copy_recovery_text(
                  b, i, source, id, litryn_source_revision(source), litryn_source_length(source),
                  NULL, 0, &bl) == LITRYN_OK);
        CHECK(al == bl && al <= SIZE_MAX / 2);
        if (al != 0)
        {
            unsigned char *bytes = NULL;
            CHECK(litryn_allocate(litryn_allocator_system(), al * 2, 1, (void **)&bytes) ==
                  LITRYN_OK);
            const litryn_result as = litryn_editor_view_copy_recovery_text(
                a, i, source, id, litryn_source_revision(source), litryn_source_length(source),
                bytes, al, &al);
            const litryn_result bs = litryn_editor_view_copy_recovery_text(
                b, i, source, id, litryn_source_revision(source), litryn_source_length(source),
                bytes + al, bl, &bl);
            const bool equal =
                as == LITRYN_OK && bs == LITRYN_OK && memcmp(bytes, bytes + al, al) == 0;
            litryn_deallocate(litryn_allocator_system(), bytes, al * 2, 1);
            CHECK(equal);
        }
    }
    for (size_t i = 0; i < litryn_editor_view_block_count(a); ++i)
    {
        litryn_editor_view_block av;
        litryn_editor_view_block bv;
        CHECK(litryn_editor_view_block_at(a, i, &av) == LITRYN_OK);
        CHECK(litryn_editor_view_block_at(b, i, &bv) == LITRYN_OK);
        CHECK(view_blocks_equal(av, bv, ar, br));
    }
    for (size_t i = 0; i < litryn_editor_view_run_count(a); ++i)
    {
        litryn_editor_view_run av;
        litryn_editor_view_run bv;
        CHECK(litryn_editor_view_run_at(a, i, &av) == LITRYN_OK);
        CHECK(litryn_editor_view_run_at(b, i, &bv) == LITRYN_OK);
        CHECK(view_runs_equal(av, bv, ar, br));
        size_t al;
        size_t bl;
        const litryn_u64 revision = litryn_source_revision(source);
        const size_t length = litryn_source_length(source);
        CHECK(litryn_editor_view_copy_run_text(a, i, source, id, revision, length, NULL, 0, &al,
                                               NULL) == LITRYN_OK);
        CHECK(litryn_editor_view_copy_run_text(b, i, source, id, revision, length, NULL, 0, &bl,
                                               NULL) == LITRYN_OK);
        CHECK(al == bl && al <= SIZE_MAX / 2);
        if (al != 0)
        {
            unsigned char *buffer = NULL;
            CHECK(litryn_allocate(litryn_allocator_system(), al * 2, 1, (void **)&buffer) ==
                  LITRYN_OK);
            litryn_result as = litryn_editor_view_copy_run_text(a, i, source, id, revision, length,
                                                                buffer, al, &al, NULL);
            litryn_result bs = litryn_editor_view_copy_run_text(b, i, source, id, revision, length,
                                                                buffer + al, bl, &bl, NULL);
            const bool equal =
                as == LITRYN_OK && bs == LITRYN_OK && memcmp(buffer, buffer + al, al) == 0;
            litryn_deallocate(litryn_allocator_system(), buffer, al * 2, 1);
            CHECK(equal);
        }
    }
    return true;
}
#endif
