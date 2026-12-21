#include "typesetting_pairs.h"
#include "litryn/vector.h"
#include <stdint.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* One path through the edit graph. A horizontal or vertical step skips a paragraph.
 * A diagonal keeps one, with the exact comparison that justified it. Only diagonals
 * need a trace. Links are indices because appending another match can move the vector. */
typedef struct path
{
    size_t old, now, tail;
} path;

typedef struct match
{
    path start;
    unsigned char proof;
} match;

typedef litryn_typesetting_comparison comparison;

typedef struct interval
{
    const litryn_typesetting_pairs *pairs;
    const comparison *head, *tail;
    size_t n;
} interval;

/* The comparisons at both alignments provided samples. Reuse those results
 * and only ask for another full paragraph when the samples permit a match.
 * A long insertion or deletion can leave positions neither alignment reached. */
static litryn_result candidate(const interval *g, size_t old, size_t now, unsigned char *proof)
{
    const litryn_typesetting_pairs *p = g->pairs;
    const size_t a = p->before - g->n;
    const size_t b = p->after - g->n;
    *proof = 0;
    if (old == now)
    {
        *proof = g->head[old].proof;
        return LITRYN_OK;
    }
    if (old >= a && now >= b && old - a == now - b)
    {
        *proof = g->tail[old - a].proof;
        return LITRYN_OK;
    }
    if ((old < g->n || old >= a) && (now < g->n || now >= b))
    {
        const uint32_t x = old < g->n ? g->head[old].before : g->tail[old - a].before;
        const uint32_t y = now < g->n ? g->head[now].after : g->tail[now - b].after;
        if (x != y)
        {
            return LITRYN_OK;
        }
    }
    comparison c = {0};
    TRY(p->compare(p->user, old, now, &c));
    *proof = c.proof;
    return LITRYN_OK;
}

static litryn_result emit(const litryn_typesetting_pairs *p, match *matches, size_t last)
{
    size_t next = SIZE_MAX;
    while (last != SIZE_MAX)
    {
        const size_t previous = matches[last].start.tail;
        matches[last].start.tail = next;
        next = last;
        last = previous;
    }
    while (next != SIZE_MAX)
    {
        const match *m = &matches[next];
        TRY(p->keep(p->user, m->start.old, m->start.now, m->proof));
        next = m->start.tail;
    }
    return LITRYN_OK;
}

/* Myers' furthest-reaching paths. At edit distance d, entry k has deleted k and
 * inserted d-k paragraphs. Descending k reads both parents before overwriting either.
 * The outer equal runs have already been consumed. */
static litryn_result align(const interval *g, litryn_vector *paths, litryn_vector *matches,
                           bool *done)
{
    const litryn_typesetting_pairs *p = g->pairs;
    const path start = {.tail = SIZE_MAX};
    TRY(litryn_vector_append(paths, &start, 1));
    /* Bound both the search and its trace by four passes over the input. Dense
     * changes such as renumbering every note can have quadratic edit graphs. */
    size_t left = 4 * (p->before + p->after);
    for (size_t d = 1; left; ++d)
    {
        TRY(litryn_vector_append(paths, &start, 1));
        path *row = paths->data;
        for (size_t k = d + 1; k-- > 0;)
        {
            if (!left)
            {
                return LITRYN_OK;
            }
            --left;
            const bool remove = k && row[k - 1].old < p->before;
            const bool insert = k < d && row[k].now < p->after;
            if (!remove && !insert)
            {
                row[k] = (path){.old = SIZE_MAX, .now = SIZE_MAX};
                continue;
            }
            path a;
            if (remove && (!insert || row[k - 1].old >= row[k].old))
            {
                a = row[k - 1];
                ++a.old;
            }
            else
            {
                a = row[k];
                ++a.now;
            }
            while (a.old < p->before && a.now < p->after)
            {
                if (!left)
                {
                    return LITRYN_OK;
                }
                --left;
                match m = {.start = a};
                TRY(candidate(g, m.start.old, m.start.now, &m.proof));
                if (!m.proof)
                {
                    break;
                }
                TRY(litryn_vector_append(matches, &m, 1));
                a.tail = matches->length - 1;
                ++a.old;
                ++a.now;
            }
            if (a.old == p->before && a.now == p->after)
            {
                *done = true;
                return emit(p, matches->data, a.tail);
            }
            row[k] = a;
        }
    }
    return LITRYN_OK;
}

/* The two alignments known at the ends. Pick the transition keeping the most
 * equal pairs, even when no short edit script connects them. */
static litryn_result ends(const litryn_typesetting_pairs *p, litryn_vector *storage,
                          litryn_vector *paths, litryn_vector *matches)
{
    const size_t n = p->before < p->after ? p->before : p->after;
    const size_t old = p->before - n;
    const size_t now = p->after - n;
    TRY(litryn_vector_reserve_exact(storage, 2 * n));
    comparison *head = storage->data;
    comparison *tail = head + n;
    size_t kept = 0;
    for (size_t k = 0; k < n; ++k)
    {
        TRY(p->compare(p->user, k, k, &head[k]));
        if (old || now)
        {
            TRY(p->compare(p->user, old + k, now + k, &tail[k]));
            kept += tail[k].proof != 0;
        }
    }
    const interval middle = {.pairs = p, .head = head, .tail = tail, .n = n};
    bool done = false;
    TRY(align(&middle, paths, matches, &done));
    if (done)
    {
        return LITRYN_OK;
    }
    size_t best = kept;
    size_t place = n;
    if (old || now)
    {
        place = 0;
        for (size_t k = 0; k < n; ++k)
        {
            kept += head[k].proof != 0;
            kept -= tail[k].proof != 0;
            if (kept > best)
            {
                best = kept;
                place = k + 1;
            }
        }
    }
    for (size_t k = 0; k < n; ++k)
    {
        if (k < place && head[k].proof)
        {
            TRY(p->keep(p->user, k, k, head[k].proof));
        }
        else if (k >= place && tail[k].proof)
        {
            TRY(p->keep(p->user, old + k, now + k, tail[k].proof));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typesetting_pair_runs(const litryn_typesetting_pairs *p,
                                           litryn_allocator allocator)
{
    if (!p->before || !p->after)
    {
        return LITRYN_OK;
    }
    /* The first pair and the last pair are already known to differ. With just
     * one paragraph on one side, only interior positions can still match. */
    if (p->before == 1 || p->after == 1)
    {
        const size_t n = p->before == 1 ? p->after : p->before;
        for (size_t i = 1; i < n - 1; ++i)
        {
            comparison c = {0};
            const size_t old = p->before == 1 ? 0 : i;
            const size_t now = p->after == 1 ? 0 : i;
            TRY(p->compare(p->user, old, now, &c));
            if (c.proof)
            {
                return p->keep(p->user, old, now, c.proof);
            }
        }
        return LITRYN_OK;
    }
    if (p->before > SIZE_MAX / 4 || p->after > SIZE_MAX / 4 - p->before)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_vector paths = {0};
    litryn_vector matches = {0};
    litryn_vector storage = {0};
    TRY(litryn_vector_init(&paths, allocator, sizeof(path), _Alignof(path)));
    TRY(litryn_vector_init(&matches, allocator, sizeof(match), _Alignof(match)));
    TRY(litryn_vector_init(&storage, allocator, sizeof(comparison), _Alignof(comparison)));
    const litryn_result s = ends(p, &storage, &paths, &matches);
    litryn_vector_destroy(&paths);
    litryn_vector_destroy(&matches);
    litryn_vector_destroy(&storage);
    return s;
}
