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

/* Replacements arrive in order, even when their records do not. */
static size_t earlier(const litryn_vector *gone, size_t index)
{
    const displaced *items = gone->data;
    size_t lo = 0;
    size_t hi = gone->length;
    while (lo < hi)
    {
        const size_t middle = lo + (hi - lo) / 2;
        if (items[middle].index < index)
        {
            lo = middle + 1;
        }
        else
        {
            hi = middle;
        }
    }
    return lo < gone->length && items[lo].index == index && items[lo].id ? lo : SIZE_MAX;
}

bool litryn_driver_build_displaced(const litryn_driver_build *b, const litryn_driver_chunk *prior)
{
    return b && b->displaced && prior && earlier(b->displaced, prior->index) != SIZE_MAX;
}

/* Once all claims are settled only unclaimed ids leave the stage. */
size_t litryn_driver_unclaimed(litryn_vector *gone)
{
    displaced *items = gone->data;
    size_t n = 0;
    for (size_t i = 0; i < gone->length; ++i)
    {
        if (items[i].id)
        {
            items[n++] = items[i];
        }
    }
    return n;
}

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
        TRY(litryn_vector_reserve(&w->candidates, end - at));
        w->candidates.length = end - at;
        candidate *c = w->candidates.data;
        for (size_t i = 0; i < end - at; ++i)
        {
            c[i].next = 0;
        }
        /* Claim old occurrences before sorting. An equal record made
         * earlier must never take an id already retained further on. */
        for (size_t i = 0; i < n; ++i)
        {
            if (!p[i].retained)
            {
                continue;
            }
            const size_t j = p[i].retained - 1;
            if (j < at)
            {
                const size_t k = earlier(&w->gone, j);
                if (k == SIZE_MAX)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ((displaced *)w->gone.data)[k].id = 0;
            }
            else
            {
                if (j >= end || c[j - at].next)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                c[j - at].next = SIZE_MAX;
            }
            litryn_driver_chunk now;
            litryn_driver_chunk was;
            litryn_driver_made_chunk(&w->build, i, &now);
            litryn_driver_chunk_of(w->last, litryn_blocks_get(&w->last->chunks, j), j, &was);
            if (now.id != was.id || now.record != was.record ||
                !litryn_driver_same_chunk(&now, &was, w->last->prefix_size))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            p[i].backdated = true;
            ++w->report->backdated;
        }
        /* Index only the unclaimed occurrences. Compact toward the front so
         * each old claim is read before that slot can be overwritten. */
        size_t m = 0;
        bool ordered = true;
        for (size_t j = at; j < end; ++j)
        {
            if (c[j - at].next)
            {
                continue;
            }
            litryn_driver_chunk was;
            litryn_driver_chunk_of(w->last, litryn_blocks_get(&w->last->chunks, j), j, &was);
            c[m] = (candidate){.chunk = j};
            stage->shape(stage->user, &was, &c[m].shape);
            if (m && c[m - 1].shape > c[m].shape)
            {
                ordered = false;
            }
            ++m;
        }
        if (!ordered)
        {
            qsort(c, m, sizeof(*c), by_shape);
        }
        for (size_t i = 0; i < n; ++i)
        {
            if (p[i].backdated)
            {
                continue;
            }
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
        /* Restore old order in the space of the dead shape keys. An
         * occurrence excluded from the index was claimed explicitly. */
        if (m < end - at)
        {
            for (size_t i = 0; i < end - at; ++i)
            {
                c[i].matched = true;
            }
        }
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
            const displaced item = {.index = j, .id = id};
            TRY(litryn_vector_append(&w->gone, &item, 1));
        }
        if (n == end - at && (e->extra ? e->extra->record : NULL) != p[j - at].record)
        {
            w->same = false;
        }
    }
    return LITRYN_OK;
}
