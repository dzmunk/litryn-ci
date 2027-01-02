#include "publication_unset.h"

#include <string.h>

#include "authored_origin.h"
#include "publishing.h"

#define TRY(x) \
    do \
    { \
        const litryn_result try_ = (x); \
        if (try_ != LITRYN_OK) \
            return try_; \
    } while (0)

/* The failures past which each takes twice as many paragraphs as the one before, so that text that
 * fails everywhere takes few compositions. */
#define ALONE 8u

static void settle(litryn_publication_unset *x)
{
    const unsigned past = x->rounds > ALONE ? x->rounds - ALONE : 0;
    x->unset = (litryn_content_unset){.calls = x->calls.data,
                                      .call_count = x->calls.length,
                                      .blank = x->blank.data,
                                      .blank_count = x->blank.length,
                                      .no_maths = x->no_maths,
                                      .reach = (size_t)1 << (past < 30 ? past : 30)};
}

litryn_result litryn_publication_unset_init(litryn_publication_unset *x, litryn_allocator a)
{
    *x = (litryn_publication_unset){0};
    TRY(litryn_vector_init(&x->calls, a, sizeof(litryn_content_stand_in),
                           _Alignof(litryn_content_stand_in)));
    TRY(litryn_vector_init(&x->blank, a, sizeof(litryn_text_blank), _Alignof(litryn_text_blank)));
    settle(x);
    return LITRYN_OK;
}

void litryn_publication_unset_destroy(litryn_publication_unset *x)
{
    litryn_vector_destroy(&x->calls);
    litryn_vector_destroy(&x->blank);
}

static bool stands(const litryn_publication_unset *x, litryn_authored_handle call)
{
    const litryn_content_stand_in *all = x->calls.data;
    for (size_t i = 0; i < x->calls.length; ++i)
    {
        if (all[i].call.index == call.index)
        {
            return true;
        }
    }
    return false;
}

static litryn_result stand(litryn_publication_unset *x, litryn_authored_handle call,
                           litryn_authored_origin whole, litryn_publishing_hint hint)
{
    const litryn_content_stand_in in = {
        .call = call,
        .issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                  .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint,
                  .origin = whole,
                  .label = ""}};
    TRY(litryn_vector_append(&x->calls, &in, 1));
    litryn_content_stand_in *all = x->calls.data;
    size_t at = x->calls.length - 1;
    for (; at && all[at - 1].call.index > call.index; --at)
    {
        all[at] = all[at - 1];
    }
    all[at] = in;
    return LITRYN_OK;
}

/* The outermost call in text that begins at byte `from` and lies within `at`, or null; *whole is
 * all of it. */
static litryn_result call_within(const litryn_authored_result *authored, litryn_authored_origin at,
                                 size_t from, litryn_authored_handle *out,
                                 litryn_authored_origin *whole)
{
    litryn_authored_origin place = at;
    place.start = from;
    place.length = 1;
    litryn_authored_handle call;
    *out = litryn_authored_handle_null();
    TRY(litryn_publishing_call_in_text(authored, place, &call));
    while (litryn_authored_handle_is_valid(call))
    {
        litryn_authored_origin all;
        TRY(litryn_authored_result_whole(authored, call, &all));
        if (!litryn_authored_origin_holds(at, all))
        {
            break;
        }
        *out = call;
        *whole = all;
        TRY(litryn_publishing_call_around(authored, call, &call));
    }
    return LITRYN_OK;
}

/* The calls in text within `at` stand as their bytes, *more where one did not before. */
static litryn_result stand_within(litryn_publication_unset *x,
                                  const litryn_authored_result *authored, litryn_authored_origin at,
                                  litryn_publishing_hint hint, bool *more)
{
    const size_t end = at.start + at.length;
    for (size_t from = at.start; from < end;)
    {
        litryn_authored_handle call;
        litryn_authored_origin whole = {.start = from, .length = 1};
        TRY(call_within(authored, at, from, &call, &whole));
        if (litryn_authored_handle_is_valid(call) && !stands(x, call))
        {
            TRY(stand(x, call, whole, hint));
            *more = true;
        }
        from = whole.start + whole.length;
    }
    return LITRYN_OK;
}

/* No part of `at` stands as U+FFFD by itself. */
static void drop_within(litryn_publication_unset *x, litryn_authored_origin at)
{
    litryn_text_blank *blank = x->blank.data;
    size_t kept = 0;
    for (size_t i = 0; i < x->blank.length; ++i)
    {
        if (!litryn_authored_origin_holds(at, blank[i].at))
        {
            blank[kept++] = blank[i];
        }
    }
    x->blank.length = kept;
}

/* `at` with the places that reach into it or out of it, all of each. */
static litryn_authored_origin with_reaching(const litryn_publication_unset *x,
                                            litryn_authored_origin at)
{
    const litryn_text_blank *blank = x->blank.data;
    size_t start = at.start;
    size_t end = at.start + at.length;
    for (size_t i = 0; i < x->blank.length; ++i)
    {
        const litryn_authored_origin is = blank[i].at;
        const size_t to = is.start + is.length;
        if (is.source_entry == at.source_entry && is.start < end && to > start)
        {
            start = is.start < start ? is.start : start;
            end = to > end ? to : end;
        }
    }
    at.start = start;
    at.length = end - start;
    return at;
}

/* All within `at` stands as U+FFFD, *more where it did not before. */
static litryn_result blank_out(litryn_publication_unset *x, const litryn_authored_result *authored,
                               litryn_authored_origin at, litryn_publishing_hint hint, bool *more)
{
    if (litryn_text_blank_at(x->blank.data, x->blank.length, &at))
    {
        return LITRYN_OK;
    }
    at = with_reaching(x, at);
    litryn_content_stand_in *all = x->calls.data;
    for (size_t i = 0; i < x->calls.length; ++i)
    {
        litryn_authored_origin whole;
        TRY(litryn_authored_result_whole(authored, all[i].call, &whole));
        all[i].blank = all[i].blank || litryn_authored_origin_holds(at, whole);
    }
    *more = true;
    drop_within(x, at);
    const litryn_text_blank in = {.at = at, .hint = (unsigned)hint};
    TRY(litryn_vector_append(&x->blank, &in, 1));
    litryn_text_blank *blank = x->blank.data;
    size_t k = x->blank.length - 1;
    for (; k && (blank[k - 1].at.source_entry != at.source_entry
                     ? blank[k - 1].at.source_entry > at.source_entry
                     : blank[k - 1].at.start > at.start);
         --k)
    {
        blank[k] = blank[k - 1];
    }
    blank[k] = in;
    return LITRYN_OK;
}

/* The innermost call in text around `at` that does not stand yet stands as its bytes, in place of
 * what stands within it; *more where there is one. */
static litryn_result stand_around(litryn_publication_unset *x,
                                  const litryn_authored_result *authored, litryn_authored_origin at,
                                  litryn_publishing_hint hint, bool *more)
{
    litryn_authored_handle call;
    TRY(litryn_publishing_call_in_text(authored, at, &call));
    while (litryn_authored_handle_is_valid(call) && stands(x, call))
    {
        TRY(litryn_publishing_call_around(authored, call, &call));
    }
    if (!litryn_authored_handle_is_valid(call))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin whole;
    TRY(litryn_authored_result_whole(authored, call, &whole));
    litryn_content_stand_in *all = x->calls.data;
    size_t kept = 0;
    for (size_t i = 0; i < x->calls.length; ++i)
    {
        litryn_authored_origin in;
        TRY(litryn_authored_result_whole(authored, all[i].call, &in));
        if (!litryn_authored_origin_holds(whole, in))
        {
            all[kept++] = all[i];
        }
    }
    x->calls.length = kept;
    drop_within(x, whole);
    *more = true;
    return stand(x, call, whole, hint);
}

litryn_result litryn_publication_unset_add(litryn_publication_unset *x,
                                           const litryn_authored_result *authored,
                                           const litryn_native_report *failed, bool *more)
{
    const litryn_authored_origin all = failed->unset;
    const bool named = failed->hint != LITRYN_PUBLISHING_HINT_NONE;
    const litryn_publishing_hint hint = named ? failed->hint : LITRYN_PUBLISHING_HINT_UNSET;
    const bool found = named && failed->has_origin && failed->origin.length && x->rounds < ALONE &&
                       litryn_authored_origin_holds(all, failed->origin);
    *more = hint == LITRYN_PUBLISHING_HINT_MATH_FACE && !x->no_maths;
    x->no_maths = x->no_maths || *more;
    for (unsigned part = found ? 0 : 1; part < 2 && !*more; ++part)
    {
        const litryn_authored_origin at = part ? all : failed->origin;
        TRY(stand_within(x, authored, at, hint, more));
        TRY(*more ? LITRYN_OK : blank_out(x, authored, at, hint, more));
    }
    TRY(*more ? LITRYN_OK : stand_around(x, authored, all, hint, more));
    x->rounds += *more;
    settle(x);
    return LITRYN_OK;
}
