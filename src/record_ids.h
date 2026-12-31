#ifndef LITRYN_RECORD_IDS_H
#define LITRYN_RECORD_IDS_H
#include <litryn/allocator.h>
#include <litryn/result.h>
#include <litryn/types.h>
#include <stdbool.h>
#include <stddef.h>

/* Where a session's record chunks take their identities (PUBLISHING "Run records and page
 * views"): one counter, owned by the session and lent to each stage through its request, so that
 * every chunk made in the session has a number of its own. A chunk kept by a later publication
 * keeps its number; one made again takes a new one. Numbers start at one; zero names none, which
 * a stage lent no counter gives every chunk. */
typedef struct litryn_record_ids
{
    litryn_u64 next; /* The last number given; zero before the first. */
} litryn_record_ids;

/* The next number from `ids` in *out, or zero without a counter. A counter that has given
 * UINT64_MAX refuses (LITRYN_ERROR_LIMIT) and stays as it was: a number is never given twice. */
static inline litryn_result litryn_record_id_take(litryn_record_ids *ids, litryn_u64 *out)
{
    if (!ids)
    {
        *out = 0;
        return LITRYN_OK;
    }
    if (ids->next == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = ++ids->next;
    return LITRYN_OK;
}

/* `count` consecutive numbers from `ids` (one at least), the first in *out, or zero without a
 * counter. A counter without that many left refuses (LITRYN_ERROR_LIMIT) and stays as it was. */
static inline litryn_result litryn_record_ids_take(litryn_record_ids *ids, litryn_u64 count,
                                                   litryn_u64 *out)
{
    if (!ids)
    {
        *out = 0;
        return LITRYN_OK;
    }
    if (!count || count > UINT64_MAX - ids->next)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = ids->next + 1;
    ids->next += count;
    return LITRYN_OK;
}

/* Where a stage keeps the record chunks it makes: the allocator, which outlives every holder of
 * them, and the counter their numbers come from, NULL for chunks without one. */
typedef struct litryn_record_store
{
    litryn_allocator allocator;
    litryn_record_ids *ids;
} litryn_record_store;

/* Records [first, end) of a chunk being made that are one line's, copied as they are from the
 * chunk that named them so: the line keeps its name (litryn_record_line_name). */
typedef struct litryn_record_kept
{
    size_t first, end;
    litryn_u64 name;
} litryn_record_kept;

/* The name of a chunk's line `k`, whose records are the chunk's [first, end), for a chunk whose
 * lines took consecutive numbers from `number` on: its own number, or the name kept for it. Two
 * lines of one name have the same records but for the numbers and the place their chunks' segments
 * give them. Zero for none. `kept`, of `count`, is ascending, and *at the first not yet passed. */
static inline litryn_u64 litryn_record_line_name(litryn_u64 number, size_t k,
                                                 const litryn_record_kept *kept, size_t count,
                                                 size_t *at, size_t first, size_t end)
{
    while (*at < count && kept[*at].first < first)
    {
        ++*at;
    }
    if (number && *at < count && kept[*at].first == first && kept[*at].end == end && kept[*at].name)
    {
        return kept[*at].name;
    }
    return number ? number + k : 0;
}

/* Records are made in runs of at most LITRYN_RUN_LINES consecutive lines of one paragraph
 * (PUBLISHING "Run records and page views"). */
#define LITRYN_RUN_LINES 64u

/* Where a composed line came from (PUBLISHING "Line origins"): line `index` of the `lines` lines
 * one composition of a paragraph made, that composition named `making`, a number from the
 * session's counter (litryn_record_ids). A line a later composition keeps as it was, moved, keeps
 * its origin, so records made from it may be kept with it. A making of n lines is cut into
 * ceil(n / LITRYN_RUN_LINES) runs as near equal as can be; a run's lines are made and kept
 * together. The making takes a number for each of its runs, consecutive: run k is named
 * `making` + k. Zero `making` names no origin, which nothing else shares. */
typedef struct litryn_line_origin
{
    litryn_u64 making;
    litryn_u32 index, lines;
    /* A line made again only because its run was partly kept, though the composition found it
     * equal to a line it had: that line's origin (zero `kept_making` for none). The line keeps
     * that line's identity where records are by line though its run is new. */
    litryn_u64 kept_making;
    litryn_u32 kept_index, kept_lines;
} litryn_line_origin;

static inline bool litryn_line_origin_equal(litryn_line_origin a, litryn_line_origin b)
{
    return a.making == b.making && a.index == b.index && a.lines == b.lines &&
           a.kept_making == b.kept_making && a.kept_index == b.kept_index &&
           a.kept_lines == b.kept_lines;
}

/* The origin of the line `k` past one of origin o where both are lines of one run, kept as a run's
 * lines or not kept: each of its indexes so many further. */
static inline litryn_line_origin litryn_line_origin_on(litryn_line_origin o, size_t k)
{
    o.index += o.making ? (litryn_u32)k : 0;
    o.kept_index += o.kept_making ? (litryn_u32)k : 0;
    return o;
}

/* The id of the run of its making holding the line (litryn_line_origin): `making` + k for its
 * run k; zero for no origin. */
static inline litryn_u64 litryn_line_origin_run_id(litryn_line_origin o)
{
    if (!o.making || o.index >= o.lines)
    {
        return 0;
    }
    const litryn_u64 n = o.lines;
    const litryn_u64 runs = (n + LITRYN_RUN_LINES - 1) / LITRYN_RUN_LINES;
    return o.making + (((litryn_u64)o.index + 1) * runs - 1) / n;
}

/* The run of its making that holds the line at `index` of a making of `lines` lines (index below
 * lines): [*first, *end). */
static inline void litryn_line_origin_run(litryn_u32 lines, litryn_u32 index, litryn_u32 *first,
                                          litryn_u32 *end)
{
    const litryn_u64 n = lines;
    const litryn_u64 runs = (n + LITRYN_RUN_LINES - 1) / LITRYN_RUN_LINES;
    const litryn_u64 k = ((litryn_u64)index + 1) * runs - 1;
    const litryn_u64 at = k / n;
    *first = (litryn_u32)(at * n / runs);
    *end = (litryn_u32)((at + 1) * n / runs);
}
#endif
