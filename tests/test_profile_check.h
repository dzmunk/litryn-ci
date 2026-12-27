#ifndef LITRYN_TEST_PROFILE_CHECK_H
#define LITRYN_TEST_PROFILE_CHECK_H

#include "authored_profile.h"
#include "litryn/source.h"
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

/* How many events a projection holds. */
static size_t profile_event_count(const litryn_authored_profile_projection *projection)
{
    size_t count = 0;
    litryn_authored_profile_event event;
    while (litryn_authored_profile_projection_event(projection, count, &event) == LITRYN_OK)
    {
        ++count;
    }
    return count;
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
    CHECK(profile_event_count(left) == profile_event_count(right));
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
              profile_marks_equal(a.local_underline, b.local_underline) &&
              profile_marks_equal(a.effective_strong, b.effective_strong) &&
              profile_marks_equal(a.effective_emphasis, b.effective_emphasis) &&
              profile_marks_equal(a.effective_strike, b.effective_strike) &&
              profile_marks_equal(a.effective_underline, b.effective_underline) &&
              a.has_whole_origin == b.has_whole_origin && a.has_open_origin == b.has_open_origin &&
              a.has_close_origin == b.has_close_origin);
        CHECK(!a.has_whole_origin || profile_origins_equal(a.whole_origin, b.whole_origin));
        CHECK(!a.has_open_origin || profile_origins_equal(a.open_origin, b.open_origin));
        CHECK(!a.has_close_origin || profile_origins_equal(a.close_origin, b.close_origin));
    }
    for (size_t i = 0; i < profile_event_count(left); ++i)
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
    for (size_t i = 0; i < litryn_authored_profile_projection_block_count(left); ++i)
    {
        litryn_authored_profile_block a;
        litryn_authored_profile_block b;
        CHECK(litryn_authored_profile_projection_block(left, i, &a) == LITRYN_OK);
        CHECK(litryn_authored_profile_projection_block(right, i, &b) == LITRYN_OK);
        CHECK(a.kind == b.kind && a.root_context == b.root_context &&
              a.first_event == b.first_event && a.event_count == b.event_count &&
              a.has_empty_insertion == b.has_empty_insertion);
        CHECK(!a.has_empty_insertion ||
              profile_origins_equal(a.empty_insertion, b.empty_insertion));
    }
    return true;
}

/* One displayed text fragment's bytes, as an editor shows it: literal bytes less their suppressed
 * edges, an escape's or explicit space's scalar, one space for whitespace, a line feed for a
 * forced break; nothing for a fragment wholly suppressed (folded into the whitespace before it). */
static inline bool test_profile_fragment_text(const litryn_source *source,
                                              const litryn_authored_profile_event *event,
                                              const litryn_authored_text_fragment *fragment,
                                              unsigned char *out, size_t capacity, size_t *length)
{
    if (fragment->origin.length != 0 &&
        event->suppressed_prefix + event->suppressed_suffix == fragment->origin.length)
    {
        *length = 0;
        return true;
    }
    switch (fragment->kind)
    {
        case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            CHECK(fragment->origin.source_entry == 0);
            *length = fragment->origin.length - event->suppressed_prefix - event->suppressed_suffix;
            CHECK(*length <= capacity);
            CHECK(*length == 0 ||
                  litryn_source_copy(source, litryn_source_revision(source),
                                     fragment->origin.start + event->suppressed_prefix, *length,
                                     out) == LITRYN_OK);
            return true;
        case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
        case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
        {
            const litryn_u32 c = fragment->value;
            CHECK(capacity >= 4 && c <= 0x10ffff);
            *length = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
            static const unsigned char lead[] = {0, 0, 0xc0, 0xe0, 0xf0};
            for (size_t k = *length; k-- > 1;)
            {
                out[k] = (unsigned char)(0x80 | ((c >> (6 * (*length - 1 - k))) & 0x3f));
            }
            out[0] = (unsigned char)(*length == 1 ? c : lead[*length] | (c >> (6 * (*length - 1))));
            return true;
        }
        case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            *length = 1;
            out[0] = ' ';
            return true;
        case LITRYN_AUTHORED_TEXT_HARD_BREAK:
            *length = 1;
            out[0] = '\n';
            return true;
        case LITRYN_AUTHORED_TEXT_INVALID:
        case LITRYN_AUTHORED_TEXT_VERBATIM:
            break;
    }
    CHECK(false); /* No displayed text. */
    return false;
}

/* Whether a root child shows nothing an editor reads: a binding, or the `\\document` header. */
static inline bool test_profile_nonrendering(const litryn_authored_result *result,
                                             litryn_authored_handle child, bool *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(result, child, &info) == LITRYN_OK);
    *out = info.kind == LITRYN_AUTHORED_BINDING;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        CHECK(litryn_authored_result_construct(result, child, &construct) == LITRYN_OK);
        *out = construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT;
    }
    return true;
}

/* The profile's projection of the INDEX-th root body child of RESULT (lowered from SYNTAX) that
 * an editor reads, or NULL past them; *count receives how many there are. */
static inline bool test_profile_root_child(const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           const litryn_authored_result *result,
                                           litryn_source_id id, size_t index, size_t *count,
                                           litryn_authored_profile_projection **out)
{
    litryn_authored_handle body;
    litryn_authored_origin origin;
    litryn_authored_node_info info;
    *out = NULL;
    *count = 0;
    CHECK(litryn_authored_profile_root_content(result, &body, &origin) == LITRYN_OK);
    CHECK(litryn_authored_result_node(result, body, &info) == LITRYN_OK);
    litryn_authored_handle found = litryn_authored_handle_null();
    for (size_t c = 0; c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        bool skip;
        CHECK(litryn_authored_result_child(result, body, c, &child) == LITRYN_OK);
        CHECK(test_profile_nonrendering(result, child, &skip));
        if (!skip && (*count)++ == index)
        {
            found = child;
        }
    }
    if (!litryn_authored_handle_is_valid(found))
    {
        return true;
    }
    const litryn_authored_profile_request request = {
        .source = source,
        .syntax = syntax,
        .result = result,
        .source_id = id,
        .expected_revision = litryn_source_revision(source),
        .expected_length = litryn_source_length(source),
        .root = found};
    CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                  litryn_authored_handle_null(), &request,
                                                  out) == LITRYN_OK);
    return true;
}

/* Two lowerings of one source (an incremental result and its cold oracle) project every root
 * child alike; *blocks receives their blocks, a child the profile does not take counting one. */
static inline bool
test_profile_roots_equal(const litryn_source *source, const litryn_syntax_tree *left_syntax,
                         const litryn_authored_result *left, const litryn_syntax_tree *right_syntax,
                         const litryn_authored_result *right, litryn_source_id id, size_t *blocks)
{
    size_t count = 1;
    size_t other = 0;
    *blocks = 0;
    for (size_t c = 0; c < count; ++c)
    {
        litryn_authored_profile_projection *a = NULL;
        litryn_authored_profile_projection *b = NULL;
        CHECK(test_profile_root_child(source, left_syntax, left, id, c, &count, &a));
        CHECK(test_profile_root_child(source, right_syntax, right, id, c, &other, &b));
        CHECK(count == other && (a != NULL) == (b != NULL));
        if (a)
        {
            const bool equal = test_profile_projections_equal(a, b);
            *blocks +=
                litryn_authored_profile_projection_disposition(a) == LITRYN_AUTHORED_PROFILE_VALID
                    ? litryn_authored_profile_projection_block_count(a)
                    : 1;
            litryn_authored_profile_projection_destroy(a);
            litryn_authored_profile_projection_destroy(b);
            CHECK(equal);
        }
    }
    return true;
}

#endif
