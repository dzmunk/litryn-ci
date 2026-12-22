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

/* The state placing carries into a paragraph (place_paragraphs): its column, what that column has
 * used and whether it holds lines (where it started and how many it holds), the virtual suffix's
 * extent, the lines before the paragraph and how many of them are placed, and the columns past
 * which the text skips the note areas. Every column after `column` is as the flow made it, unread.
 * `open` when placing carries more than these: a list's marker standing before the paragraph, or
 * a table the paragraph goes on with. */
typedef struct flow_cursor
{
    size_t column, line, placed, column_first, column_lines, text_columns;
    litryn_layout_unit used, virtual_used;
    bool open;
} flow_cursor;

/* What placement reads of a column's frame (place_paragraphs' first baselines). */
typedef struct column_frame
{
    unsigned char first_baseline;
    bool along;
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

struct litryn_publishing_flow_result
{
    litryn_allocator allocator;
    litryn_publishing_flow_view view;
    /* Each paragraph's flow_cursor, as placed or taken; and what placement read of each column's
     * frame and of the plan: what a later flow compares before it takes from this one. */
    litryn_vector cursors, column_frames;
    placement_inputs inputs;
    /* The frames of view.publishing, read once: the model is immutable while it is bound. */
    const litryn_publishing_frame *frames;
    size_t frame_count;
    litryn_vector columns, lines;
    litryn_vector rings;  /* Shaped frames' outlines (litryn_publishing_flow_column.outline_*). */
    litryn_vector chords; /* Path frames' paths (litryn_publishing_flow_column.chord_*). */
    litryn_vector wrap_outlines; /* Outline wraps (litryn_publishing_flow_column.wrap_*). */
    /* The blocks the wraps make in each column (litryn_publishing_wraps), read at the column's
     * first placed line: `wrap_reads` holds a column_wraps per column read so far, by column,
     * and `wrap_blocks` their blocks. The model is immutable while the flow is built, so a
     * column's blocks are the same at each of its lines. */
    litryn_vector wrap_reads, wrap_blocks;
    litryn_publishing_wrap_sources wrap_sources;
    bool wraps_ignored;           /* The request's: no wrap is read. */
    litryn_layout_unit narrowest; /* The thread's narrowest column, which sets lane widths. */
    /* With footnotes, while the text is placed: the thread's columns, past which it goes on in
     * the virtual suffix, not in the areas after them; else SIZE_MAX. */
    size_t text_columns;
};

/* What a flow takes from the last one (litryn_publishing_flow_request.previous): the paragraphs
 * [changed, changed + count) are new, every other one has the inputs it had in `was`, those after
 * the range from changed + count_was there on. */
typedef struct flow_take
{
    const litryn_publishing_flow_result *was;
    size_t changed, count, count_was;
} flow_take;

/* Whether the flow can take the previous placement up to the change. */
bool litryn_flow_can_take(const litryn_publishing_flow_result *r, const flow_take *t);
/* Restore that prefix and the partial column at its end. */
litryn_result litryn_flow_take_prefix(litryn_publishing_flow_result *r, const flow_take *t);
/* Whether the remaining placement is identical at this paragraph boundary. */
bool litryn_flow_converged(const litryn_publishing_flow_result *r, const flow_take *t, size_t pi,
                           const flow_cursor *here);
/* Append the corresponding suffix after convergence, shifting line indices. */
litryn_result litryn_flow_take_suffix(litryn_publishing_flow_result *r, const flow_take *t,
                                      size_t pi, const flow_cursor *here);
#endif
