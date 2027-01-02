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

litryn_result litryn_plan_claim_take(litryn_vector *claims, size_t *held, size_t paragraph,
                                     size_t first, size_t end, bool *taken)
{
    const litryn_plan_claim *last =
        claims->length ? (const litryn_plan_claim *)claims->data + claims->length - 1 : NULL;
    *taken = first >= *held && paragraph != SIZE_MAX && (!last || last->paragraph <= paragraph);
    if (*taken && (!last || last->held != held || last->paragraph != paragraph))
    {
        const litryn_plan_claim claim = {.held = held, .before = *held, .paragraph = paragraph};
        const litryn_result status = litryn_vector_append(claims, &claim, 1);
        if (status != LITRYN_OK)
        {
            *taken = false;
            return status;
        }
    }
    *held = *taken ? end : *held;
    return LITRYN_OK;
}

void litryn_plan_claims_rewind(litryn_vector *claims, size_t first)
{
    const litryn_plan_claim *all = claims->data;
    for (; claims->length && all[claims->length - 1].paragraph >= first; --claims->length)
    {
        *all[claims->length - 1].held = all[claims->length - 1].before;
    }
}
