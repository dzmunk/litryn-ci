#ifndef LITRYN_EDIT_MAP_H
#define LITRYN_EDIT_MAP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What one edit did to each numbering a publication's records use (ROADMAP "One incremental
 * design"): in each known space, runs in order, apart, each of which made the last numbers
 * [start, end) the numbers from where that start is now, `length` of them; every last number past
 * a run's end and before the next run moved by the growth of the runs before it. Made once, by the
 * stage that knows the edit, and read by every stage that takes its last records: a record's
 * number outside the runs moves so, and one inside a run belongs to what the edit made again.
 * Numbers are source bytes of the document itself (source entry zero), logical bytes of a story's
 * text, its items, mappings, suppliers and chunks, and its realization's occurrences and
 * typography contexts. A space with more runs than a map holds is not known. */
typedef enum litryn_edit_space
{
    LITRYN_EDIT_SOURCE,
    LITRYN_EDIT_LOGICAL,
    LITRYN_EDIT_ITEMS,
    LITRYN_EDIT_MAPPINGS,
    LITRYN_EDIT_SUPPLIERS,
    LITRYN_EDIT_CHUNKS,
    LITRYN_EDIT_OCCURRENCES,
    LITRYN_EDIT_CONTEXTS,
    LITRYN_EDIT_SPACES
} litryn_edit_space;

/* The runs a space holds at most: a paragraph's and a footnote body's made apart, and a few more.
 */
#define LITRYN_EDIT_RUNS 4

typedef struct litryn_edit_range
{
    size_t start, end, length;
} litryn_edit_range;

typedef struct litryn_edit_map
{
    unsigned known;  /* Bit s: space s's runs are stated. */
    unsigned failed; /* Bit s: space s had more runs than the map holds. */
    unsigned char runs[LITRYN_EDIT_SPACES];
    litryn_edit_range range[LITRYN_EDIT_SPACES][LITRYN_EDIT_RUNS];
} litryn_edit_map;

typedef enum litryn_edit_side
{
    LITRYN_EDIT_UNKNOWN, /* The space is not stated: nothing is known of the number. */
    LITRYN_EDIT_BEFORE,  /* Before the first run. */
    LITRYN_EDIT_INSIDE,  /* Made again by the edit: no number of the last records maps there. */
    LITRYN_EDIT_AFTER    /* Past a run, before the next. */
} litryn_edit_side;

/* A run of space `s` after those stated: last numbers [start, end), `length` numbers now. One
 * beginning before the last one's end, or one more than the map holds, leaves the space unknown. */
static inline void litryn_edit_map_state(litryn_edit_map *m, litryn_edit_space s, size_t start,
                                         size_t end, size_t length)
{
    const unsigned bit = 1u << s;
    const size_t k = m->runs[s];
    if ((m->failed & bit) || k == LITRYN_EDIT_RUNS || end < start ||
        (k && start < m->range[s][k - 1].end))
    {
        m->failed |= bit;
        m->known &= ~bit;
        return;
    }
    m->range[s][k] = (litryn_edit_range){start, end, length};
    m->runs[s] = (unsigned char)(k + 1);
    m->known |= bit;
}

/* Space `s`'s runs, `*count` of them; none where it is not known. */
static inline const litryn_edit_range *litryn_edit_map_runs(const litryn_edit_map *m,
                                                            litryn_edit_space s, size_t *count)
{
    *count = m && (m->known & (1u << s)) ? m->runs[s] : 0;
    return m ? m->range[s] : NULL;
}

/* Where last number `at` of space `s` lies against the edit, and with BEFORE or AFTER, its number
 * now. An empty run is an insertion: a number at it is after it. */
static inline litryn_edit_side litryn_edit_map_side(const litryn_edit_map *m, litryn_edit_space s,
                                                    size_t at, size_t *now)
{
    if (!m || !(m->known & (1u << s)))
    {
        return LITRYN_EDIT_UNKNOWN;
    }
    size_t moved = 0; /* Modular: exact either way. */
    for (size_t k = 0; k < m->runs[s]; ++k)
    {
        const litryn_edit_range *r = &m->range[s][k];
        if (at < r->start)
        {
            *now = at + moved;
            return k ? LITRYN_EDIT_AFTER : LITRYN_EDIT_BEFORE;
        }
        if (at < r->end)
        {
            return LITRYN_EDIT_INSIDE;
        }
        moved += r->length - (r->end - r->start);
    }
    *now = at + moved;
    return LITRYN_EDIT_AFTER;
}

/* A walk over the numbers now, in increasing order, against runs in order and apart as a map's
 * (litryn_edit_range, as many as a stage states): the last number each was. */
typedef struct litryn_edit_walk
{
    const litryn_edit_range *runs;
    size_t count;
    size_t k;     /* The first run not yet passed, */
    size_t moved; /* and the growth of the runs before it, modular. */
} litryn_edit_walk;

static inline litryn_edit_walk litryn_edit_walk_of(const litryn_edit_range *runs, size_t count)
{
    return (litryn_edit_walk){.runs = runs, .count = count};
}

/* The last number of number `now`, SIZE_MAX for one a run made: `now` no less than the last asked.
 */
static inline size_t litryn_edit_walk_from(litryn_edit_walk *w, size_t now)
{
    for (; w->k < w->count; ++w->k)
    {
        const litryn_edit_range *r = &w->runs[w->k];
        const size_t start = r->start + w->moved;
        if (now < start)
        {
            break;
        }
        if (now - start < r->length)
        {
            return SIZE_MAX;
        }
        w->moved += r->length - (r->end - r->start);
    }
    return now - w->moved;
}

/* The growth of space `s`: its new length less its old, modular. */
static inline size_t litryn_edit_map_growth(const litryn_edit_map *m, litryn_edit_space s)
{
    size_t grown = 0;
    for (size_t k = 0; k < m->runs[s]; ++k)
    {
        grown += m->range[s][k].length - (m->range[s][k].end - m->range[s][k].start);
    }
    return grown;
}
#endif
