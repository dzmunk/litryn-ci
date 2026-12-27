#ifndef LITRYN_EDIT_MAP_H
#define LITRYN_EDIT_MAP_H
#include "litryn/allocator.h"
#include "litryn/vector.h"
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
 * text, its items, mappings and chunks, its realization's occurrences and typography contexts, and
 * its footnotes and endnotes in the order of their marks. A space holds as many runs as the edit
 * made. */
typedef enum litryn_edit_space
{
    LITRYN_EDIT_SOURCE,
    LITRYN_EDIT_LOGICAL,
    LITRYN_EDIT_ITEMS,
    LITRYN_EDIT_MAPPINGS,
    LITRYN_EDIT_CHUNKS,
    LITRYN_EDIT_OCCURRENCES,
    LITRYN_EDIT_CONTEXTS,
    LITRYN_EDIT_FOOTNOTES,
    LITRYN_EDIT_ENDNOTES,
    LITRYN_EDIT_SPACES
} litryn_edit_space;

typedef struct litryn_edit_range
{
    size_t start, end, length;
} litryn_edit_range;

/* Each nonzero stamp names a single sequence in the owner's lifetime.
 * A range names records replaced from that sequence. The caller certifies
 * that every gap keeps the same records with constant displacements. */
typedef struct litryn_edit_source
{
    uint64_t stamp, from;
    const void *ranges;
    size_t count;
    litryn_edit_range (*change)(const void *ranges, size_t i);
    /* Optional nomination within a replacement, in the coordinates of
     * from. It grants no reuse without comparing the complete inputs. */
    const void *records;
    size_t (*previous)(const void *records, size_t now);
} litryn_edit_source;

/* Last transition held by a consumer. It may read several successors
 * of one input, e.g. successive passes that lay out a single edit. */
typedef struct litryn_edit_lineage
{
    uint64_t stamp, from;
    size_t before, count;
    litryn_edit_range *ranges;
} litryn_edit_lineage;

/* Stage a succession without modifying the previous lineage. Incompatible
 * or missing evidence leaves only the new stamp, no certified gaps. */
litryn_result litryn_edit_successor(litryn_allocator, const litryn_edit_source *,
                                    const litryn_edit_lineage *, size_t was, size_t now,
                                    litryn_edit_lineage *);
litryn_result litryn_edit_lineage_copy(litryn_allocator, const litryn_edit_lineage *,
                                       litryn_edit_lineage *out);
void litryn_edit_lineage_destroy(litryn_allocator, litryn_edit_lineage *);

/* A space's runs, in order and apart, and before each the growth of those before it. */
typedef struct litryn_edit_runs
{
    litryn_edit_range *range;
    size_t *moved; /* moved[k]: the growth of runs [0, k), modular. */
    size_t count, capacity;
} litryn_edit_runs;

/* Its runs are held in `allocator`'s storage, as many as the edit made. A map of zeros with only
 * `known` bits set states those spaces unchanged and holds nothing (no init, no destroy). */
typedef struct litryn_edit_map
{
    litryn_allocator allocator;
    unsigned known;  /* Bit s: space s's runs are stated. */
    unsigned failed; /* Bit s: space s was stated out of order. */
    litryn_edit_runs space[LITRYN_EDIT_SPACES];
} litryn_edit_map;

typedef enum litryn_edit_side
{
    LITRYN_EDIT_UNKNOWN, /* The space is not stated: nothing is known of the number. */
    LITRYN_EDIT_BEFORE,  /* Before the first run. */
    LITRYN_EDIT_INSIDE,  /* Made again by the edit: no number of the last records maps there. */
    LITRYN_EDIT_AFTER    /* Past a run, before the next. */
} litryn_edit_side;

/* An empty map holding its runs in `allocator`: no space known. */
void litryn_edit_map_init(litryn_edit_map *m, litryn_allocator allocator);
/* No space known, the storage kept. */
void litryn_edit_map_clear(litryn_edit_map *m);
void litryn_edit_map_destroy(litryn_edit_map *m);

/* A run of space `s` after those stated: last numbers [start, end), `length` numbers now. One
 * beginning before the last one's end leaves the space unknown. The storage for it failing, the
 * space is left unknown and that failure returned. */
litryn_result litryn_edit_map_state(litryn_edit_map *m, litryn_edit_space s, size_t start,
                                    size_t end, size_t length);

/* States that the runs stated are all there are: every space is known, one with no run unchanged,
 * but those whose statement failed. */
void litryn_edit_map_settle(litryn_edit_map *m);

/* Space `s`'s runs, `*count` of them; none where it is not known. */
static inline const litryn_edit_range *litryn_edit_map_runs(const litryn_edit_map *m,
                                                            litryn_edit_space s, size_t *count)
{
    *count = m && (m->known & (1u << s)) ? m->space[s].count : 0;
    return m ? m->space[s].range : NULL;
}

/* The read-only index of one space, also usable on the runs a stage already holds. */
typedef struct litryn_edit_index
{
    const litryn_edit_range *range;
    const size_t *moved;
    size_t count;
} litryn_edit_index;

/* Check that the runs account for the two lengths. Borrow them and the caller's count
 * offsets, one per change, and return the number of unchanged records. */
litryn_result litryn_edit_index_build(const litryn_edit_range *range, size_t count, size_t before,
                                      size_t after, size_t *offsets, litryn_edit_index *out,
                                      size_t *kept);

/* Previous number of now, or SIZE_MAX and (if asked) the index of the run that made it. */
size_t litryn_edit_index_last(const litryn_edit_index *r, size_t now, size_t *changed);
/* The previous numbers at which now may have stood, the likelier first: its own or, where a run
 * made it, those as far from the run's start and from its end; SIZE_MAX for one the run did not
 * replace. */
void litryn_edit_index_places(const litryn_edit_index *r, size_t now, size_t places[2]);
/* Whether a run made any of the numbers now [from, to), or made none in a place between two. */
bool litryn_edit_index_meets(const litryn_edit_index *r, size_t from, size_t to);
/* How many runs stand at or before number `now`: two numbers no run made moved alike where as many
 * do. */
size_t litryn_edit_index_standing(const litryn_edit_index *r, size_t now);

/* How many runs begin at or before last number `at`. */
static inline size_t litryn_edit_index_begun(const litryn_edit_index *r, size_t at)
{
    size_t lo = 0;
    size_t hi = r->count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (r->range[mid].start <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* Whether a run replaced any of last numbers [at, at + length), or made numbers between two of
 * them; `begun` runs begin at or before `at`. */
static inline bool litryn_edit_index_splits(const litryn_edit_index *r, size_t begun, size_t at,
                                            size_t length)
{
    return (begun < r->count && r->range[begun].start - at < length) ||
           (begun && at < r->range[begun - 1].end);
}

/* Where last number `at` of space `s` lies against the edit, and with BEFORE or AFTER, its number
 * now: a search of the runs. An empty run is an insertion: a number at it is after it. */
static inline litryn_edit_side litryn_edit_index_interval(const litryn_edit_index *r, size_t at,
                                                          size_t length, size_t *now)
{
    const size_t lo = litryn_edit_index_begun(r, at);
    if (litryn_edit_index_splits(r, lo, at, length))
    {
        return LITRYN_EDIT_INSIDE;
    }
    if (lo == 0)
    {
        *now = at;
        return LITRYN_EDIT_BEFORE;
    }
    const litryn_edit_range *last = &r->range[lo - 1];
    /* Modular: exact either way. */
    *now = at + r->moved[lo - 1] + (last->length - (last->end - last->start));
    return LITRYN_EDIT_AFTER;
}

static inline litryn_edit_side litryn_edit_index_side(const litryn_edit_index *r, size_t at,
                                                      size_t *now)
{
    return litryn_edit_index_interval(r, at, 1, now);
}

static inline litryn_edit_index litryn_edit_map_index(const litryn_edit_map *m, litryn_edit_space s)
{
    const litryn_edit_runs *r = &m->space[s];
    return (litryn_edit_index){r->range, r->moved, r->count};
}

static inline litryn_edit_side litryn_edit_map_side(const litryn_edit_map *m, litryn_edit_space s,
                                                    size_t at, size_t *now)
{
    if (!m || !(m->known & (1u << s)))
    {
        return LITRYN_EDIT_UNKNOWN;
    }
    const litryn_edit_index index = litryn_edit_map_index(m, s);
    return litryn_edit_index_side(&index, at, now);
}

/* The growth of space `s`'s first `k` runs (k at most their count), modular. */
static inline size_t litryn_edit_index_moved(const litryn_edit_index *r, size_t k)
{
    if (!k)
    {
        return 0;
    }
    const litryn_edit_range *last = &r->range[k - 1];
    return r->moved[k - 1] + (last->length - (last->end - last->start));
}

/* The last numbers between two runs, before the first or past the last: `count` of them, perhaps
 * none, the first `from`, which is `to` now. */
typedef struct litryn_edit_gap
{
    size_t from, to, count;
} litryn_edit_gap;

/* Gap k, which run k ends, of `was` last numbers in all; the one past the last run where k is
 * their count. */
static inline litryn_edit_gap litryn_edit_index_gap(const litryn_edit_index *r, size_t k,
                                                    size_t was)
{
    const size_t from = k ? r->range[k - 1].end : 0;
    return (litryn_edit_gap){.from = from,
                             .to = from + litryn_edit_index_moved(r, k),
                             .count = (k < r->count ? r->range[k].start : was) - from};
}

/* How many of the last numbers its runs replaced; they made as many and their growth. */
static inline size_t litryn_edit_index_replaced(const litryn_edit_index *r)
{
    size_t replaced = 0;
    for (size_t k = 0; k < r->count; ++k)
    {
        replaced += r->range[k].end - r->range[k].start;
    }
    return replaced;
}

/* Where last number `at` stands now: for one a run replaced, the first number that run made. */
static inline size_t litryn_edit_index_place(const litryn_edit_index *r, size_t at)
{
    const size_t k = litryn_edit_index_begun(r, at);
    if (!k)
    {
        return at;
    }
    const litryn_edit_range *run = &r->range[k - 1];
    return at < run->end ? run->start + r->moved[k - 1] : at + litryn_edit_index_moved(r, k);
}

static inline size_t litryn_edit_map_moved(const litryn_edit_map *m, litryn_edit_space s, size_t k)
{
    const litryn_edit_index index = litryn_edit_map_index(m, s);
    return litryn_edit_index_moved(&index, k);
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

/* After a successful walk_from, the number of consecutive retained entries,
 * including that entry, before a changed run or the end of the sequence. */
static inline size_t litryn_edit_walk_kept(const litryn_edit_walk *w, size_t from, size_t remaining)
{
    if (w->k == w->count)
    {
        return remaining;
    }
    const size_t count = w->runs[w->k].start - from;
    return count < remaining ? count : remaining;
}

/* The growth of space `s`: its new length less its old, modular. */
static inline size_t litryn_edit_map_growth(const litryn_edit_map *m, litryn_edit_space s)
{
    return litryn_edit_map_moved(m, s, m->space[s].count);
}

/* Two validated change lists from one common sequence to two successors.
 * Walk the changes from the first successor to the second. A record is
 * retained only if both kept it from the common sequence. */
bool litryn_edit_between(litryn_edit_walk *from, litryn_edit_walk *to, litryn_edit_range *out);

/* Runs a stage finds, in order and apart, and their index, in the storage of one allocator: zeros
 * hold none. */
typedef struct litryn_edit_list
{
    litryn_vector ranges; /* litryn_edit_range. */
    litryn_vector moved;  /* Their index's (size_t). */
} litryn_edit_list;

litryn_result litryn_edit_list_init(litryn_edit_list *, litryn_allocator);
void litryn_edit_list_destroy(litryn_edit_list *);
/* Their index, borrowed from the list, once they account for how many numbers there were (`was`)
 * and are (`now`). */
litryn_result litryn_edit_list_settle(litryn_edit_list *, size_t was, size_t now,
                                      litryn_edit_index *out);

/* What a stage left of a text: runs of paragraphs it did not take as they were, ascending, one or
 * more that it took between two, and run k of `lines` the lines of run k of `paragraphs`, perhaps
 * none. Every paragraph and line outside them is the last text's, its number moved by the growth
 * of the runs before it. The optimizer's runs (litryn_paragraph_optimizer_report.stretches) each
 * made a paragraph or more into one or more; a composition's (litryn_line_compose_patch.made) may
 * be insertions and deletions. */
typedef struct litryn_paragraph_stretches
{
    litryn_edit_index paragraphs, lines;
} litryn_paragraph_stretches;

/* The stretches a stage finds: zeros hold none. */
typedef struct litryn_stretch_list
{
    litryn_edit_list paragraphs, lines;
} litryn_stretch_list;

litryn_result litryn_stretch_list_init(litryn_stretch_list *, litryn_allocator);
void litryn_stretch_list_clear(litryn_stretch_list *);
void litryn_stretch_list_destroy(litryn_stretch_list *);
/* The next stretch: the last text's paragraphs [paragraphs.start, .end), `length` now, and their
 * lines. */
litryn_result litryn_stretch_list_add(litryn_stretch_list *, litryn_edit_range paragraphs,
                                      litryn_edit_range lines);
/* Their indexes, borrowed from the list, once they account for the paragraphs and lines there were
 * (`was`) and are (`now`). */
litryn_result litryn_stretch_list_settle(litryn_stretch_list *, const size_t was[2],
                                         const size_t now[2], litryn_paragraph_stretches *out);

/* One edit after another: `next`, `count` ranges of the second in the numbering the first left,
 * made one change with `ranges` (litryn_edit_range), the first's, in the numbering before it; each
 * list in order, no range beginning before the last one's end. What meets or touches is one range.
 * On a failure `ranges` is as it was. */
litryn_result litryn_edit_ranges_follow(litryn_vector *ranges, const litryn_edit_range *next,
                                        size_t count);

#endif
