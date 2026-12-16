#ifndef LITRYN_EDIT_MAP_H
#define LITRYN_EDIT_MAP_H
#include <stdbool.h>
#include <stddef.h>

/* What one edit did to each numbering a publication's records use (ROADMAP "One incremental
 * design"): in each known space, the last numbers [start, end) became [start, start + length), and
 * every last number at or past `end` moved by the growth. Made once, by the stage that knows the
 * edit, and read by every stage that takes its last records: a record's number before the range
 * stays, one past it moves, and one inside it belongs to what the edit made again. Numbers are
 * source bytes of the document itself (source entry zero), logical bytes of a story's text, its
 * items, mappings, suppliers and chunks. */
typedef enum litryn_edit_space
{
    LITRYN_EDIT_SOURCE,
    LITRYN_EDIT_LOGICAL,
    LITRYN_EDIT_ITEMS,
    LITRYN_EDIT_MAPPINGS,
    LITRYN_EDIT_SUPPLIERS,
    LITRYN_EDIT_CHUNKS,
    LITRYN_EDIT_SPACES
} litryn_edit_space;

typedef struct litryn_edit_range
{
    size_t start, end, length;
} litryn_edit_range;

typedef struct litryn_edit_map
{
    unsigned known; /* Bit s: space s's range is stated. */
    litryn_edit_range range[LITRYN_EDIT_SPACES];
} litryn_edit_map;

typedef enum litryn_edit_side
{
    LITRYN_EDIT_UNKNOWN, /* The space is not stated: nothing is known of the number. */
    LITRYN_EDIT_BEFORE,
    LITRYN_EDIT_INSIDE, /* Made again by the edit: no number of the last records maps there. */
    LITRYN_EDIT_AFTER
} litryn_edit_side;

static inline void litryn_edit_map_state(litryn_edit_map *m, litryn_edit_space s, size_t start,
                                         size_t end, size_t length)
{
    m->range[s] = (litryn_edit_range){start, end, length};
    m->known |= 1u << s;
}

/* Where last number `at` of space `s` lies against the edit, and with BEFORE or AFTER, its number
 * now. An empty range is an insertion: a number at it is after it. */
static inline litryn_edit_side litryn_edit_map_side(const litryn_edit_map *m, litryn_edit_space s,
                                                    size_t at, size_t *now)
{
    if (!m || !(m->known & (1u << s)))
    {
        return LITRYN_EDIT_UNKNOWN;
    }
    const litryn_edit_range *r = &m->range[s];
    if (at < r->start)
    {
        *now = at;
        return LITRYN_EDIT_BEFORE;
    }
    if (at < r->end)
    {
        return LITRYN_EDIT_INSIDE;
    }
    *now = at - r->end + r->start + r->length; /* Modular: exact either way. */
    return LITRYN_EDIT_AFTER;
}

/* The growth of space `s`: its new length less its old, modular. */
static inline size_t litryn_edit_map_growth(const litryn_edit_map *m, litryn_edit_space s)
{
    const litryn_edit_range *r = &m->range[s];
    return r->length - (r->end - r->start);
}
#endif
