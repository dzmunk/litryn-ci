#ifndef LITRYN_NATIVE_PACKET_NUMBERS_H
#define LITRYN_NATIVE_PACKET_NUMBERS_H

#include "litryn/vector.h"
#include "native_edit.h"

/* What a publication counts through its texts, each a number its records name: a packet's page says
 * them for each run of its lines (litryn_line_run) relative to the runs before. A place in a text
 * (a cell's start) is the text's own already. */
enum
{
    NUMBER_ORDER, /* A line's place in reading order; every line has one. */
    NUMBER_FRAME, /* The frame it stands in; a run's lines have one. */
    NUMBER_CLUSTER,
    NUMBER_TARGET,
    NUMBER_GROUP,
    NUMBER_COMPONENT,
    NUMBER_PLACE,
    NUMBERS
};

/* The smallest and the largest of each number that some lines' records have; one they have none of
 * has a smallest above its largest. */
typedef struct litryn_packet_numbers
{
    litryn_u64 low[NUMBERS], high[NUMBERS];
} litryn_packet_numbers;

static inline void litryn_packet_numbers_clear(litryn_packet_numbers *n)
{
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        n->low[k] = UINT64_MAX;
        n->high[k] = 0;
    }
}

static inline bool litryn_packet_numbers_have(const litryn_packet_numbers *n, size_t k)
{
    return n->low[k] <= n->high[k];
}

static inline void litryn_packet_numbers_add(litryn_packet_numbers *n, size_t k, litryn_u64 low,
                                             litryn_u64 high)
{
    n->low[k] = low < n->low[k] ? low : n->low[k];
    n->high[k] = high > n->high[k] ? high : n->high[k];
}

/* Records of one segment that some lines hold: which of its chunk's they are, where they are moved
 * to, and what their lines and each number they have is added to. Those of the same chunk, moved
 * and added to alike, are the same records. */
typedef struct litryn_packet_part
{
    litryn_u64 chunk; /* The chunk's number (litryn_record_ids), zero for none. */
    size_t first, count;
    litryn_i64 x, y;
    litryn_u64 line, base[NUMBERS]; /* Zero for a number they have none of. */
    unsigned has;                   /* Bit 1 << k: they have number k. */
    bool cells;                     /* The editing index's; else the inspection's. */
} litryn_packet_part;

/* The segments of both indexes that hold one page's records, read run after run: a run may end
 * within a segment, at one of its lines. `region` and `cell` count within the current ones. */
typedef struct litryn_packet_number_cursor
{
    const litryn_native_inspection *inspection;
    const litryn_native_edit *edit;
    size_t region_segment, regions_left, region;
    size_t cell_segment, cells_left, cell;
    litryn_vector *parts; /* Optional: gains the parts read (litryn_packet_part). */
} litryn_packet_number_cursor;

/* The numbers of every record left on a line before line `stop`, all but the lines' own (their
 * reading orders and frame), from the segments' extents and the chunks' tables of their lines: no
 * record is read. */
litryn_result litryn_packet_numbers_read(litryn_packet_number_cursor *, size_t stop,
                                         litryn_packet_numbers *);

#endif
