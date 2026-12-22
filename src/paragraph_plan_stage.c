#include "paragraph_plan_stage.h"

typedef struct plan_run
{
    /* first in this build, from in the source, prior plans held before this run. */
    size_t first, from, count, prior;
    litryn_plan_bases bases;
} plan_run;

litryn_result litryn_plan_ranges_init(litryn_plan_ranges *r, litryn_allocator allocator)
{
    *r = (litryn_plan_ranges){0};
    return litryn_vector_init(&r->runs, allocator, sizeof(plan_run), _Alignof(plan_run));
}

void litryn_plan_ranges_destroy(litryn_plan_ranges *r)
{
    litryn_driver_sequence_drop(r->source);
    litryn_vector_destroy(&r->runs);
    *r = (litryn_plan_ranges){0};
}

static litryn_result take(litryn_plan_ranges *r, const litryn_driver_sequence *source, size_t limit,
                          size_t first, size_t from, size_t count, litryn_plan_bases bases)
{
    const plan_run *runs = r->runs.data;
    const plan_run *last = r->runs.length ? &runs[r->runs.length - 1] : NULL;
    if (!source || (r->source && r->source != source) || !count || count > SIZE_MAX - first ||
        (last && last->first + last->count > first) || from > limit || count > limit - from)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const plan_run run = {first, from, count, r->held, bases};
    litryn_result s = litryn_vector_append(&r->runs, &run, 1);
    if (s == LITRYN_OK)
    {
        if (!r->source)
        {
            litryn_driver_sequence_hold(source);
            r->source = source;
        }
        r->held += count;
    }
    return s;
}

litryn_result litryn_plan_ranges_take(litryn_plan_ranges *r, const litryn_driver_sequence *source,
                                      size_t first, size_t from, size_t count,
                                      litryn_plan_bases bases)
{
    return take(r, source, source ? litryn_driver_sequence_count(source) : 0, first, from, count,
                bases);
}

litryn_result litryn_plan_ranges_take_lines(litryn_plan_ranges *r,
                                            const litryn_driver_sequence *source, size_t space,
                                            size_t first, size_t from, size_t count,
                                            litryn_plan_bases bases)
{
    if (!source || space >= LITRYN_DRIVER_SPACES)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(source, totals);
    return take(r, source, totals[space], first, from, count, bases);
}

const litryn_plan_bases *litryn_plan_ranges_read(const litryn_plan_ranges *r, size_t paragraph,
                                                 size_t *index)
{
    const plan_run *runs = r->runs.data;
    size_t lo = 0;
    size_t hi = r->runs.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (runs[mid].first <= paragraph)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        *index = paragraph;
        return NULL;
    }
    const plan_run *run = &runs[lo - 1];
    const size_t offset = paragraph - run->first;
    if (offset < run->count)
    {
        *index = run->from + offset;
        return &run->bases;
    }
    *index = paragraph - run->prior - run->count;
    return NULL;
}

bool litryn_plan_ranges_index(const litryn_plan_ranges *r, size_t paragraph, size_t *index)
{
    return litryn_plan_ranges_read(r, paragraph, index) != NULL;
}

void litryn_plan_ranges_rewind(litryn_plan_ranges *r, size_t first)
{
    plan_run *runs = r->runs.data;
    while (r->runs.length)
    {
        plan_run *last = &runs[r->runs.length - 1];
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
    litryn_driver_sequence_drop(r->source);
    r->source = NULL;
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
