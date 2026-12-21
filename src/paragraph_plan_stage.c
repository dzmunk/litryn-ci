#include "paragraph_plan_stage.h"

typedef struct plan_run
{
    /* first in this build, from in the source, prior plans held before this run. */
    size_t first, from, count, prior;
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

litryn_result litryn_plan_ranges_take(litryn_plan_ranges *r, const litryn_driver_sequence *source,
                                      size_t first, size_t from, size_t count)
{
    const plan_run *runs = r->runs.data;
    const plan_run *last = r->runs.length ? &runs[r->runs.length - 1] : NULL;
    if (!source || (r->source && r->source != source) || !count || count > SIZE_MAX - first ||
        (last && last->first + last->count > first) ||
        from > litryn_driver_sequence_count(source) ||
        count > litryn_driver_sequence_count(source) - from)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const plan_run run = {first, from, count, r->held};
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

bool litryn_plan_ranges_index(const litryn_plan_ranges *r, size_t paragraph, size_t *index)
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
        return false;
    }
    const plan_run *run = &runs[lo - 1];
    const size_t offset = paragraph - run->first;
    if (offset < run->count)
    {
        *index = run->from + offset;
        return true;
    }
    *index = paragraph - run->prior - run->count;
    return false;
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
