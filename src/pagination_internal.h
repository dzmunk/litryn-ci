#ifndef LITRYN_PAGINATION_INTERNAL_H
#define LITRYN_PAGINATION_INTERNAL_H
#include "pagination.h"
#include <litryn/vector.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* The state placing carries into a paragraph (place_paragraphs) besides its columns: the column it
 * is in, the column count in the virtual suffix, and what the suffix has used. */
typedef struct flow_cursor
{
    size_t column;
    litryn_layout_unit virtual_used;
} flow_cursor;

/* Current frame inputs for line placement, sizing and alignment. */
typedef struct column_frame
{
    unsigned columns;
    unsigned char first_baseline, vertical_align;
    bool along, grow;
    litryn_layout_unit first_length; /* A first baseline's length, materialized; else zero. */
} column_frame;

/* The baseline grid placement reads: the publishing model's, the plan's tolerance. */
typedef struct grid
{
    litryn_layout_unit increment, start, tolerance; /* Zero increment: no grid. */
} grid;

/* What placement reads of the plan apart from its paragraphs' own values. */
typedef struct placement_inputs
{
    grid g;
    bool opens_page, grid, wraps_ignored;
    litryn_layout_unit note_gap;
    size_t area_count, note_count, notes_from, paragraphs;
} placement_inputs;

typedef struct column_wraps
{
    size_t first, count;
    bool read;
} column_wraps;

/* Text wrap, placed apart from the optimizer: the blocks of column `column`,
 * read from the graph (litryn_publishing_wraps), and the stretches a band of `height` from `used`
 * leaves: its room (the column, or a shaped frame's stretches) less every block meeting it, those
 * at least a quarter of the column's width, left to right, in stretches[0..2 * *count).
 * PLACE_WRAP_ROOM with one or more, PLACE_WRAP_DOWN to *below with none, PLACE_WRAP_NEXT when a
 * jump-column block meets it, PLACE_WRAP_NONE when no block does (and the frame is not shaped). */
typedef enum wrap_room
{
    PLACE_WRAP_NONE,
    PLACE_WRAP_ROOM,
    PLACE_WRAP_DOWN,
    PLACE_WRAP_NEXT
} wrap_room;

litryn_result litryn_flow_wrap_room(litryn_publishing_flow_result *r, size_t column,
                                    litryn_layout_unit used, litryn_layout_unit height,
                                    wrap_room *out,
                                    litryn_layout_unit stretches[2 * LITRYN_PUBLISHING_STRETCHES],
                                    size_t *count, litryn_layout_unit *below);

/* A line set in a stretch of its column, of a flow that holds no lines: its number from the
 * column's first line, and the stretch on the page. */
typedef struct line_stretch
{
    size_t line;
    litryn_layout_unit left, right;
} line_stretch;

/* Where the last of a table's rows in a column ends from the column's top: at its cells' insets or
 * its least height, below its lines, or at the footer rows' repeated below it. */
typedef struct column_foot
{
    size_t column;
    litryn_layout_unit end;
} column_foot;

struct litryn_publishing_flow_result
{
    litryn_allocator allocator;
    litryn_publishing_flow_view view;
    /* What placement read of each column's frame and of the plan: what a later flow compares
     * before it takes from this one. */
    litryn_vector column_frames;
    placement_inputs inputs;
    litryn_vector columns;
    /* The lines placed so far, every one's record unless `follows`: then each is read where the
     * plan put it (litryn_publishing_flow_lines). */
    litryn_vector lines;
    size_t line_count;
    bool follows;
    litryn_publishing_flow_position (*position_at)(const void *user, size_t line);
    const void *position_user;
    /* The paragraphs placed one by one: runs of them, each its first and its end (size_t). */
    litryn_vector placed;
    /* Where the text ended, its lines and how many of them are placed; the footnotes' follow. */
    flow_cursor text_end;
    size_t text_lines, text_placed;
    /* The thread's columns [changed[0], changed[1]) it placed text in; the others hold the text the
     * last flow's do. */
    size_t changed[2];
    litryn_vector rings;  /* Shaped frames' outlines (litryn_publishing_flow_column.outline_*). */
    litryn_vector chords; /* Path frames' paths (litryn_publishing_flow_column.chord_*). */
    litryn_vector wrap_outlines; /* Outline wraps (litryn_publishing_flow_column.wrap_*). */
    /* The blocks the wraps make in each column, the graph's (litryn_publishing_wraps) and those of
     * the text's own `objects`, read at the column's first placed line: `wrap_reads` holds a
     * column_wraps per column read so far, by column, and `wrap_blocks` their blocks. The model is
     * immutable while the flow is built, so a column's blocks are the same at each of its lines. */
    litryn_vector wrap_reads, wrap_blocks;
    /* The plan's blocks (litryn_publishing_flow_plan.block_at), for a later flow to compare. */
    litryn_vector blocks;
    /* The lines set in a stretch of their column (line_stretch), by column
     * (litryn_publishing_flow_column.beside_first), when it `follows`. */
    litryn_vector beside;
    litryn_vector row_feet; /* Of the columns where a table's row stands (column_foot). */
    litryn_publishing_wrap_sources wrap_sources;
    const litryn_publishing_flow_object *objects; /* The request's, while it is built. */
    size_t object_count;
    bool wraps_ignored;           /* The request's: no wrap is read. */
    litryn_layout_unit narrowest; /* The thread's narrowest column, which sets lane widths. */
    /* With footnotes, while the text is placed: the thread's columns, past which it goes on in
     * the virtual suffix, not in the areas after them; else SIZE_MAX. */
    size_t text_columns;
};

/* The composition block layout's lines are of, once every result between them has as many lines. */
litryn_result litryn_flow_composition(litryn_block_layout_reader *blocks,
                                      litryn_line_compose_view *out);

/* What a flow takes from the last one (litryn_publishing_flow_request.previous): the paragraphs
 * [changed, end) are other than they were or start elsewhere, every other one has the inputs and
 * the start it had in `was`. */
typedef struct flow_take
{
    const litryn_publishing_flow_result *was;
    const litryn_publishing_flow_plan *plan;
    size_t changed, end;
    size_t columns; /* Of the thread, the note areas after them. */

    /* The wraps' blocks that are other than the last flow's: from `top` in column `first` to
     * `bottom` in column `last`; `first` SIZE_MAX: none is. */
    struct
    {
        size_t first, last;
        litryn_layout_unit top, bottom;
    } blocks;
} flow_take;

/* Where the wraps' blocks are other than in the last flow (flow_take.blocks). */
void litryn_flow_blocks_changed(const litryn_publishing_flow_result *r, flow_take *take);

/* Whether the flow can take the last placement of the paragraphs before `from`, which composition
 * starts at `start`: before the range, of the text. */
bool litryn_flow_can_take(const litryn_publishing_flow_result *r, const flow_take *t, size_t from,
                          const litryn_publishing_flow_carry *start);
/* Those paragraphs' `lines` lines as the last flow placed them, and the partial column at their
 * end. */
litryn_result litryn_flow_take_prefix(litryn_publishing_flow_result *r, const flow_take *t,
                                      const litryn_publishing_flow_carry *start, size_t lines,
                                      flow_cursor *here);
/* Whether the rest of the text stands as in the last flow: placing reached a paragraph past the
 * range, whose lines are to end at `text`, with the state composition starts it from (`start`), and
 * the thread's columns from there on are the last flow's. */
bool litryn_flow_converged(const litryn_publishing_flow_result *r, const flow_take *t,
                           const litryn_publishing_flow_carry *start, const flow_cursor *here,
                           size_t text);
/* The rest of the text's lines, up to `text`, as the last flow placed them. */
litryn_result litryn_flow_take_suffix(litryn_publishing_flow_result *r, const flow_take *t,
                                      size_t text, flow_cursor *here);
/* The footnotes' lines, up to `lines`, as the last flow placed them, once the text and the areas'
 * first column are reached: where every area is the last flow's, which it filled from its top, or
 * where a line of the text is not placed, and so none of theirs. False where they are to be
 * placed. */
bool litryn_flow_take_notes(litryn_publishing_flow_result *r, const flow_take *t, size_t lines);
#endif
