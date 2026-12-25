#include "paragraph_plan_stage.h"
#include <stdint.h>

litryn_result litryn_plan_ranges_init(litryn_plan_ranges *r, litryn_allocator allocator)
{
    *r = (litryn_plan_ranges){0};
    return litryn_vector_init(&r->runs, allocator, sizeof(litryn_plan_range),
                              _Alignof(litryn_plan_range));
}

void litryn_plan_ranges_destroy(litryn_plan_ranges *r)
{
    litryn_vector_destroy(&r->runs);
    *r = (litryn_plan_ranges){0};
}

litryn_result litryn_plan_ranges_take(litryn_plan_ranges *r, size_t first, size_t count)
{
    litryn_plan_range *runs = r->runs.data;
    litryn_plan_range *last = r->runs.length ? &runs[r->runs.length - 1] : NULL;
    if (!count || count > SIZE_MAX - first || (last && last->first + last->count > first))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (last && last->first + last->count == first)
    {
        last->count += count;
    }
    else
    {
        const litryn_plan_range run = {.first = first, .count = count, .prior = r->held};
        litryn_result s = litryn_vector_append(&r->runs, &run, 1);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    r->held += count;
    return LITRYN_OK;
}

/* The last range starting at or before record `at`; NULL without one. */
static const litryn_plan_range *range_before(const litryn_plan_ranges *r, size_t at)
{
    const litryn_plan_range *runs = r->runs.data;
    size_t lo = 0;
    size_t hi = r->runs.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (runs[mid].first <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo ? &runs[lo - 1] : NULL;
}

size_t litryn_plan_ranges_end(const litryn_plan_ranges *r, size_t at)
{
    const litryn_plan_range *run = range_before(r, at);
    return run && at - run->first < run->count ? run->first + run->count : at;
}

bool litryn_plan_ranges_held(const litryn_plan_ranges *r, size_t at, size_t *slot)
{
    const litryn_plan_range *run = range_before(r, at);
    if (run && at - run->first < run->count)
    {
        return true;
    }
    *slot = run ? at - run->prior - run->count : at;
    return false;
}

void litryn_plan_ranges_rewind(litryn_plan_ranges *r, size_t first)
{
    litryn_plan_range *runs = r->runs.data;
    while (r->runs.length)
    {
        litryn_plan_range *last = &runs[r->runs.length - 1];
        if (last->first < first)
        {
            if (first - last->first < last->count)
            {
                last->count = first - last->first;
            }
            r->held = last->prior + last->count;
            return;
        }
        --r->runs.length;
    }
    r->held = 0;
}

bool litryn_plan_claim_take(litryn_plan_claim **last, litryn_plan_claim *claim, size_t paragraph)
{
    if (claim->owner || paragraph == SIZE_MAX || (*last && (*last)->owner > paragraph + 1))
    {
        return false;
    }
    *claim = (litryn_plan_claim){.previous = *last, .owner = paragraph + 1};
    *last = claim;
    return true;
}

void litryn_plan_claims_rewind(litryn_plan_claim **last, size_t first)
{
    while (*last && (*last)->owner > first)
    {
        litryn_plan_claim *claim = *last;
        *last = claim->previous;
        *claim = (litryn_plan_claim){0};
    }
}
