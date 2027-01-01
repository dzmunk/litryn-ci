#include "chunk_driver_internal.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static int by_shape(const void *a, const void *b)
{
    const candidate *x = a;
    const candidate *y = b;
    return x->shape != y->shape ? (x->shape > y->shape) - (x->shape < y->shape)
                                : (x->chunk > y->chunk) - (x->chunk < y->chunk);
}

/* The waiting chunks, which replace the last chunks [region, region_end), each standing for one
 * of those its record equals (found by shape among them alone, so the work follows the run made),
 * backdated; the replaced ids none stands for are gone. Whether every waiting chunk holds the
 * record of the one at its place. */
litryn_result litryn_driver_backdate(walk *w)
{
    const size_t at = w->region;
    const size_t end = w->region_end;
    w->region = SIZE_MAX;
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_driver_stage *stage = w->stage;
    pending *p = w->build.chunks.data;
    const size_t n = w->build.chunks.length;
    litryn_vector_clear(&w->candidates);
    if (stage->equal && n)
    {
        const size_t m = end - at;
        TRY(litryn_vector_reserve(&w->candidates, m));
        w->candidates.length = m;
        candidate *c = w->candidates.data;
        bool ordered = true;
        for (size_t k = 0; k < m; ++k)
        {
            litryn_driver_chunk was;
            litryn_driver_chunk_of(w->last, litryn_blocks_get(&w->last->chunks, at + k), at + k,
                                   &was);
            c[k] = (candidate){.chunk = at + k};
            stage->shape(stage->user, &was, &c[k].shape);
            ordered = ordered && (!k || c[k - 1].shape <= c[k].shape);
        }
        if (!ordered)
        {
            qsort(c, m, sizeof(*c), by_shape);
        }
        for (size_t i = 0; i < n; ++i)
        {
            litryn_driver_chunk now;
            litryn_driver_made_chunk(&w->build, i, &now);
            litryn_u64 shape = 0;
            stage->shape(stage->user, &now, &shape);
            size_t lo = 0;
            size_t hi = m;
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (c[mid].shape < shape)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            /* Keep the first unmatched candidate of each run reachable.
             * Collapse only claimed neighbours. A rejected candidate can
             * still match another record of this shape. */
            size_t run = lo;
            while (lo < m && c[lo].shape == shape)
            {
                ++w->report->candidate_visits;
                if (c[lo].next)
                {
                    lo = c[lo].next;
                    c[run].next = lo;
                    continue;
                }
                litryn_driver_chunk was;
                litryn_driver_chunk_of(w->last, litryn_blocks_get(&w->last->chunks, c[lo].chunk),
                                       c[lo].chunk, &was);
                bool equal = false;
                ++w->report->equal_calls;
                TRY(stage->equal(stage->user, &now, &was, &equal));
                if (!equal)
                {
                    ++lo;
                    run = lo;
                    continue;
                }
                if (was.record)
                {
                    w->build.records->hold(w->build.records->user, was.record);
                }
                if (p[i].record)
                {
                    w->build.records->drop(w->build.records->user, p[i].record);
                }
                p[i].record = was.record;
                p[i].id = was.id;
                p[i].backdated = true;
                c[lo].next = lo + 1;
                c[run].next = lo + 1;
                ++w->report->backdated;
                break;
            }
        }
        /* Restore old order in the space of the dead shape keys. */
        for (size_t i = 0; i < m; ++i)
        {
            c[c[i].chunk - at].matched = c[i].next != 0;
        }
    }
    const candidate *c = w->candidates.data;
    for (size_t j = at; j < end; ++j)
    {
        const entry *e = litryn_blocks_get(&w->last->chunks, j);
        const litryn_u64 id = e->extra ? e->extra->id : 0;
        if (id && !(w->candidates.length && c[j - at].matched))
        {
            TRY(litryn_vector_append(&w->gone, &id, 1));
        }
        if (n == end - at && (e->extra ? e->extra->record : NULL) != p[j - at].record)
        {
            w->same = false;
        }
    }
    return LITRYN_OK;
}
