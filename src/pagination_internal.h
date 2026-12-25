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
    /* The paragraphs placed one by one (litryn_publishing_flow_run). */
    litryn_vector placed;
    /* The view's line_changes, and up to which line of the last flow, and of this one, they are
     * told: past it, the next lines found to stand end a run. */
    litryn_edit_list line_list;
    size_t told[2];
    /* Where the text ended, its lines and how many of them are placed; the footnotes' follow. */
    flow_cursor text_end;
    size_t text_lines, text_placed;
    /* With footnotes, a byte for each column of the thread: 1 where the notes marked in it, and
     * those its area leaves out, are checked, its text or an area that tells of them being other
     * than the last flow's. */
    litryn_vector changed;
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

/* A paragraph's record (litryn_publishing_flow_plan.record_at), none without records. */
static inline const litryn_paragraph_record *plan_record(const litryn_publishing_flow_plan *plan,
                                                         size_t paragraph)
{
    static const litryn_paragraph_record none = {
        .setup = {.first_line_end = SIZE_MAX, .first_floor = -1}};
    return plan->record_at ? plan->record_at(plan->record_user, paragraph) : &none;
}

/* Whether the plan's records have an input (LITRYN_PARAGRAPH_HAS_*). */
static inline bool plan_has(const litryn_publishing_flow_plan *plan, unsigned input)
{
    return plan->record_at && (plan->record_has & input);
}

/* A paragraph's hanging marker end, zero for none. */
static inline litryn_layout_unit plan_hanging(const litryn_publishing_flow_plan *plan,
                                              size_t paragraph)
{
    return plan_has(plan, LITRYN_PARAGRAPH_HAS_INDENTS) ? plan_record(plan, paragraph)->hanging_end
                                                        : 0;
}

/* The lines before paragraph `i`, which may be the end. */
static inline size_t lines_to(litryn_block_layout_reader *blocks, size_t i)
{
    return i < blocks->paragraph_count ? litryn_block_layout_paragraph_at(blocks, i).first_line
                                       : blocks->line_count;
}

/* What a column holds: its box's extent, or a balanced frame's (litryn_publishing_flow_balance). */
static inline litryn_layout_unit capacity(const litryn_publishing_flow_result *r, size_t column)
{
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[column];
    return (column - r->view.balance.first_column < r->view.balance.column_count
                ? r->view.balance.extent
                : c->box.bottom - c->box.top) -
           c->reserve;
}

/* What a flow takes from the last one (litryn_publishing_flow_request.previous), in the order of
 * its lines. */
typedef struct flow_take
{
    const litryn_publishing_flow_result *was;
    const litryn_publishing_flow_plan *plan;
    const litryn_paragraph_stretches *stretches;
    size_t thread;   /* The thread's columns, the note areas after them. */
    size_t stretch;  /* The first stretch that does not end before the next paragraph. */
    size_t alike[2]; /* Columns of the thread found the last flow's, whole. */
    size_t area;     /* The last flow's column of its first area not passed. */
} flow_take;

/* Whether the last flow can be taken from at all: what placement reads of the plan is what it was,
 * and the stretches tell of both flows. */
bool litryn_flow_can_take(const litryn_publishing_flow_result *r, const flow_take *t,
                          const litryn_block_layout_reader *blocks);
/* From paragraph `pi` of the text, where placing stands `here`, the paragraphs up to *end as the
 * last flow placed them: those that stand, as far as their columns do. *end is `pi` where none is
 * taken; then the paragraphs up to *limit are to be placed, all of one stretch or all standing. */
litryn_result litryn_flow_take_text(litryn_publishing_flow_result *r, flow_take *t,
                                    litryn_block_layout_reader *blocks, size_t pi,
                                    flow_cursor *here, size_t *end, size_t *limit);
/* The thread's columns past the one the text ends in, `end`, that have other room for notes than
 * they had, told as changed. */
void litryn_flow_room_changed(litryn_publishing_flow_result *r, const flow_take *t, size_t end);
/* The notes marked in the thread's columns [from, end), and those owed to them, are to be checked
 * (litryn_publishing_flow_result.changed). */
void litryn_flow_columns_changed(litryn_publishing_flow_result *r, size_t from, size_t end);

/* The footnotes, once the text is placed: whether their areas can be taken, all of the text placed
 * in both flows. */
bool litryn_flow_can_take_notes(const litryn_publishing_flow_result *r, const flow_take *t);
/* Whether the area in column `column` is the last flow's at the same column's foot and holds, as
 * the plan states it (`area`), the lines it held. Asked of the areas in order, once each. */
bool litryn_flow_area_stands(litryn_publishing_flow_result *r, flow_take *t, size_t column,
                             const litryn_publishing_flow_area *area);
/* The lines of the area last found to stand, as the last flow placed them. */
litryn_result litryn_flow_take_area(litryn_publishing_flow_result *r, const flow_take *t,
                                    size_t column);
/* Once every area is asked of: the lines from here to `lines`, which no area holds, where they are
 * those the last flow left; *taken tells. */
litryn_result litryn_flow_take_rest(litryn_publishing_flow_result *r, flow_take *t, size_t lines,
                                    bool *taken);
/* The view's line_changes, once every line is placed or taken. */
litryn_result litryn_flow_changes_settle(litryn_publishing_flow_result *r,
                                         const litryn_publishing_flow_result *was);
#endif
