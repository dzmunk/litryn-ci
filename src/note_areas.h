#ifndef LITRYN_NOTE_AREAS_H
#define LITRYN_NOTE_AREAS_H
#include "chunk_driver.h"
#include "layout_unit.h"

/* The footnote areas of a flow (litryn_paragraph_flow.note_bodies): a sequence with a chunk for
 * each of its regions in order, the region's number its place there. A chunk counts the note lines
 * its area holds and, when it holds any, itself; its record is the area's height below the region's
 * text, the gap above it excluded, and a flag marks one higher than its region. Note lines fill the
 * areas in order, so a line's area is found by
 * the sums of the counts and its place in it by the heights from the area's first line: neither is
 * stored for a line. An edit makes again the chunks of the regions it placed text in and shares the
 * others, whatever the lines before them count. */
enum
{
    LITRYN_NOTE_AREA_LINES,
    LITRYN_NOTE_AREA_REGIONS
};

/* One region's area as it was filled: no lines, no area. */
typedef struct litryn_note_area_fill
{
    size_t lines;
    litryn_layout_unit height;
    bool past; /* Higher than its region, no region from there on holding what it opens with. */
} litryn_note_area_fill;

/* A region's area as its sequence holds it: how many areas are before it, its first line among the
 * notes' lines, and what it holds. */
typedef struct litryn_note_area_place
{
    size_t region, ordinal, first;
    litryn_note_area_fill fill;
} litryn_note_area_place;

litryn_result litryn_note_areas_build(litryn_allocator, const litryn_note_area_fill *, size_t count,
                                      litryn_driver_sequence **out);

/* The last sequence's regions [first, end) became `count` ones, filled as the fills from `from` on:
 * as many, but for those that reach its last. */
typedef struct litryn_note_areas_part
{
    size_t first, end, from, count;
} litryn_note_areas_part;

/* `last` with the regions of the parts, ascending and apart, replaced by their fills. Where these
 * are the regions' own it is `last` itself, held. */
litryn_result litryn_note_areas_splice(litryn_allocator, const litryn_driver_sequence *last,
                                       const litryn_note_areas_part *, size_t count,
                                       const litryn_note_area_fill *, litryn_driver_sequence **out);
/* Region `region`'s, and the one holding note line `line`: false where the sequence has none. */
bool litryn_note_area_at(const litryn_driver_sequence *, size_t region, litryn_note_area_place *);
bool litryn_note_area_holding(const litryn_driver_sequence *, size_t line,
                              litryn_note_area_place *);
/* The `ordinal`th area. */
bool litryn_note_area_nth(const litryn_driver_sequence *, size_t ordinal, litryn_note_area_place *);
/* The first area higher than its region, in region `from` or after it: false for none. */
bool litryn_note_area_past(const litryn_driver_sequence *, size_t from, litryn_note_area_place *);
/* How many regions hold an area, and how many lines all of them do. */
void litryn_note_areas_totals(const litryn_driver_sequence *, size_t *areas, size_t *lines);
/* The oracle: the same areas in the same regions. */
bool litryn_note_areas_equal(const litryn_driver_sequence *, const litryn_driver_sequence *);
#endif
