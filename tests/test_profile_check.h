#ifndef LITRYN_TEST_PROFILE_CHECK_H
#define LITRYN_TEST_PROFILE_CHECK_H

#include "authored_profile.h"
#include "test.h"

static bool profile_origins_equal(litryn_authored_origin left, litryn_authored_origin right)
{
    return left.source_entry == right.source_entry && left.start == right.start &&
           left.length == right.length && left.role == right.role &&
           left.occurrence == right.occurrence;
}

static bool profile_marks_equal(litryn_authored_profile_mark left,
                                litryn_authored_profile_mark right)
{
    return left.value == right.value && left.has_supplier == right.has_supplier &&
           (!left.has_supplier || profile_origins_equal(left.origin, right.origin));
}

static bool test_profile_projections_equal(const litryn_authored_profile_projection *left,
                                           const litryn_authored_profile_projection *right)
{
    CHECK(litryn_authored_profile_projection_disposition(left) ==
          litryn_authored_profile_projection_disposition(right));
    CHECK(litryn_authored_profile_projection_reason(left) ==
          litryn_authored_profile_projection_reason(right));
    CHECK(litryn_authored_profile_projection_block_count(left) ==
          litryn_authored_profile_projection_block_count(right));
    CHECK(litryn_authored_profile_projection_context_count(left) ==
          litryn_authored_profile_projection_context_count(right));
    CHECK(litryn_authored_profile_projection_event_count(left) ==
          litryn_authored_profile_projection_event_count(right));
    for (size_t i = 0; i < litryn_authored_profile_projection_context_count(left); ++i)
    {
        litryn_authored_profile_context a;
        litryn_authored_profile_context b;
        CHECK(litryn_authored_profile_projection_context(left, i, &a) == LITRYN_OK &&
              litryn_authored_profile_projection_context(right, i, &b) == LITRYN_OK);
        CHECK(a.kind == b.kind && a.parent == b.parent &&
              profile_marks_equal(a.local_strong, b.local_strong) &&
              profile_marks_equal(a.local_emphasis, b.local_emphasis) &&
              profile_marks_equal(a.local_strike, b.local_strike) &&
              profile_marks_equal(a.effective_strong, b.effective_strong) &&
              profile_marks_equal(a.effective_emphasis, b.effective_emphasis) &&
              profile_marks_equal(a.effective_strike, b.effective_strike) &&
              a.has_whole_origin == b.has_whole_origin && a.has_open_origin == b.has_open_origin &&
              a.has_close_origin == b.has_close_origin);
        CHECK(!a.has_whole_origin || profile_origins_equal(a.whole_origin, b.whole_origin));
        CHECK(!a.has_open_origin || profile_origins_equal(a.open_origin, b.open_origin));
        CHECK(!a.has_close_origin || profile_origins_equal(a.close_origin, b.close_origin));
    }
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(left); ++i)
    {
        litryn_authored_profile_event a;
        litryn_authored_profile_event b;
        CHECK(litryn_authored_profile_projection_event(left, i, &a) == LITRYN_OK);
        CHECK(litryn_authored_profile_projection_event(right, i, &b) == LITRYN_OK);
        CHECK(a.kind == b.kind && a.context == b.context && a.fragment == b.fragment &&
              a.suppressed_prefix == b.suppressed_prefix &&
              a.suppressed_suffix == b.suppressed_suffix && a.line_prefix == b.line_prefix &&
              a.line_prefix_fragments == b.line_prefix_fragments &&
              a.ordinary_extension == b.ordinary_extension &&
              a.ordinary_fragments == b.ordinary_fragments);
        if (a.kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            litryn_authored_text_fragment fa;
            litryn_authored_text_fragment fb;
            CHECK(litryn_authored_profile_projection_fragment(left, i, &fa) == LITRYN_OK);
            CHECK(litryn_authored_profile_projection_fragment(right, i, &fb) == LITRYN_OK);
            CHECK(fa.kind == fb.kind && fa.value == fb.value &&
                  profile_origins_equal(fa.origin, fb.origin) &&
                  fa.has_secondary_origin == fb.has_secondary_origin &&
                  (!fa.has_secondary_origin ||
                   profile_origins_equal(fa.secondary_origin, fb.secondary_origin)));
        }
    }
    if (litryn_authored_profile_projection_block_count(left) != 0)
    {
        litryn_authored_profile_block a;
        litryn_authored_profile_block b;
        CHECK(litryn_authored_profile_projection_block(left, 0, &a) == LITRYN_OK);
        CHECK(litryn_authored_profile_projection_block(right, 0, &b) == LITRYN_OK);
        CHECK(a.kind == b.kind && a.root_context == b.root_context &&
              a.first_event == b.first_event && a.event_count == b.event_count &&
              a.has_empty_insertion == b.has_empty_insertion);
        CHECK(!a.has_empty_insertion ||
              profile_origins_equal(a.empty_insertion, b.empty_insertion));
    }
    return true;
}

#endif
