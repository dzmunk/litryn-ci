#ifndef LITRYN_PARAGRAPH_RECORD_H
#define LITRYN_PARAGRAPH_RECORD_H
#include "layout_unit.h"
#include "litryn/types.h"
#include <stdbool.h>
#include <stddef.h>

/* A paragraph's space before and after. */
typedef struct litryn_paragraph_block_space
{
    litryn_layout_unit before, after;
} litryn_paragraph_block_space;

/* A paragraph's keep policy. */
typedef struct litryn_paragraph_keep
{
    /* 0/1 impose no minimum. Larger values (at most 8) require that many
     * physical lines before/after each finite-region split in a paragraph.
     * A paragraph entirely inside one region is exempt. */
    unsigned char minimum_before, minimum_after;
    /* Zero: none. Else the paragraph keeps with the next (one keep group), its last line in
     * the finite region of the next one's first with_next lines (all of them when it has
     * fewer). Any count: a keep longer than its region breaks as a paragraph does. */
    unsigned with_next;
    /* Its lines in one finite region (`keep-together`), unless its keep group opens at the top
     * of its region, where moving on gains nothing: it then breaks as any paragraph. A table
     * cell's paragraph: the rows of its table, each kept with the next until the table is known to
     * stand whole neither where it opens nor in the region after that (PARAGRAPH_OPTIMIZATION
     * "Tables"). */
    bool together;
    /* It closes a table's row that keeps with the next one so that each part of the table has two
     * body rows: where the region after its own does not hold what it keeps together, they part
     * where they stand, and no problem is told. */
    bool pair;
} litryn_paragraph_keep;

/* Whether these keeps let a paragraph of `count` lines go on in the next region after `before` of
 * them: at its end always, else with as many lines on each side as they ask. */
static inline bool litryn_paragraph_keep_parts(litryn_paragraph_keep keep, size_t before,
                                               size_t count)
{
    return before == count || (!keep.together && before >= keep.minimum_before &&
                               count - before >= keep.minimum_after);
}

/* A paragraph's drop cap (cap_lines and the rest): zero lines for none. */
typedef struct litryn_paragraph_flow_cap
{
    unsigned char lines;
    litryn_layout_unit width, pitch;
    size_t end; /* Bytes from the paragraph's start. */
} litryn_paragraph_flow_cap;

/* What a paragraph of `lines` lines takes below its last: those its drop cap reaches past them, of
 * its pitch (LANGUAGE "Drop caps"). */
static inline litryn_result litryn_paragraph_cap_rest(litryn_paragraph_flow_cap cap, size_t lines,
                                                      litryn_layout_unit *rest)
{
    const litryn_layout_unit lacking =
        cap.lines > lines ? (litryn_layout_unit)(cap.lines - lines) : 0;
    *rest = 0;
    if (lacking && cap.pitch > INT64_MAX / lacking)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *rest = lacking * cap.pitch;
    return LITRYN_OK;
}

/* A paragraph's place in a table (LANGUAGE §8), its `cell` below: it opens its cell, which starts
 * at its row's top; it opens its row (and its first cell), whose top is where the cursor stands,
 * past a full region and at the paragraph's floor; it closes its cell; it closes its row, which
 * ends at its tallest cell's end, or its row_height below its top when that is lower; it opens or
 * closes its table. The top two bits are one more than the cell's vertical alignment (1 top, 2
 * center, 3 bottom): once its row has ended, or the last row it spans, all the lines of a cell
 * stand lower by the room left below it, or by half of it. So every paragraph of a cell is nonzero,
 * one that neither opens nor closes anything too, and a paragraph outside tables zero. */
enum
{
    LITRYN_FLOW_CELL_OPENS = 1,
    LITRYN_FLOW_ROW_OPENS = 2,
    LITRYN_FLOW_CELL_CLOSES = 4,
    LITRYN_FLOW_ROW_CLOSES = 8,
    LITRYN_FLOW_TABLE_OPENS = 16,
    LITRYN_FLOW_TABLE_CLOSES = 32,
    LITRYN_FLOW_CELL_ALIGN_SHIFT = 6,
    LITRYN_FLOW_CELL_TOP = 1 << LITRYN_FLOW_CELL_ALIGN_SHIFT
};

/* A row's part of its table, its paragraphs' `row_role` below. */
enum
{
    LITRYN_FLOW_ROW_BODY = 0,
    LITRYN_FLOW_ROW_HEADER = 1,
    LITRYN_FLOW_ROW_FOOTER = 2
};

/* A paragraph's layout inputs as its story's caller states them (litryn_text_layout_frames), each
 * zero where the paragraph has none; whether the set has one is stated beside them
 * (LITRYN_PARAGRAPH_HAS_*). The fields are those of litryn_paragraph_setup and
 * litryn_paragraph_record of the same names, and: keep, its keeps; split_gutter, its lanes' gutter;
 * cell_edges, the start and end of its cell's content from its column's left; hanging_end, a list
 * marker's end, and hanging_gap, its gap. */
typedef struct litryn_paragraph_inputs
{
    litryn_paragraph_block_space spacing;
    litryn_paragraph_keep keep;
    litryn_layout_unit object_width, object_measure, table_side;
    litryn_layout_unit kept_before, first_floor, indent, hanging_end, hanging_gap, insets[2],
        line_indents[2], split_gutter, row_height, table_spaces[2], cell_edges[2], nudges[2];
    unsigned split_lanes, span_columns, row_span;
    unsigned char break_before, cell, row_role, cell_turn, anchor;
    bool line_oriented, grid_align;
    bool opens_first; /* Its break opens a first page (a break-before declaration). */
} litryn_paragraph_inputs;

/* What a search reads of a paragraph's own settings beside its composition (LANGUAGE §6), as
 * litryn_paragraph_scoring has them: its hyphens' where it hyphenates automatically, whether it
 * balances its lines where it is ragged. */
typedef struct litryn_paragraph_own_scoring
{
    litryn_layout_unit hyphenate_zone;
    litryn_u32 hyphenate_limit;
    unsigned char across;
    bool balance;
} litryn_paragraph_own_scoring;

/* The most words of a paragraph's identity a setup record holds (litryn_paragraph_setup). */
#define LITRYN_PARAGRAPH_SETUP_WORDS 16u

/* A paragraph's flow inputs as one immutable record (litryn_paragraph_flow.setup_at), made and
 * checked by its maker as litryn_paragraph_setup_check states, so the composer reads it unchecked:
 * the values the flow's per-paragraph arrays hold otherwise, a field the flow has none of holding
 * what a reader gives without it. */
typedef struct litryn_paragraph_setup
{
    litryn_paragraph_block_space space;
    litryn_layout_unit kept_before;
    litryn_paragraph_keep keep;
    litryn_paragraph_flow_cap cap;
    size_t first_line_end; /* Bytes from the paragraph's start; SIZE_MAX: none. */
    litryn_layout_unit first_metrics[2];
    litryn_layout_unit first_floor; /* Negative: none. */
    litryn_layout_unit cell_measure;
    litryn_paragraph_own_scoring scoring;
    /* What its lines' heights and measures follow from, as its key holds them beside what its
     * first lines have of their own: its strut above and below, all ones where its line takes no
     * height (record.hanging_end), its indent, its box's left and right insets (the left moves its
     * lines), its end indent, its lanes, their gutter and their measure, the columns it spans and
     * their measure, whether it stands on the baseline grid, that grid's increment and start, its
     * quarter-turned cell's measure, and its strut's ascent, which a line without text has for its
     * own (litryn_paragraph_vertical.ascent). */
    litryn_u64 identity[LITRYN_PARAGRAPH_SETUP_WORDS];
    /* Its leading in em (litryn_line_geometry_strut.leading) where its text's sizes give its lines
     * other leadings than its strut, which keys read too; an em of zero for every other. */
    litryn_quantity_length leading;
    /* The flow's break_before, line_oriented, indents, line_indents (first, end), split_lanes and
     * split_measures, cells, row_heights, table_spaces (above, below), row_roles, row_spans,
     * span_columns, span_right, span_measures and grid_align entries. */
    unsigned char break_before, cell, row_role;
    bool line_oriented, span_right, grid_align;
    unsigned split_lanes, row_span, span_columns;
    litryn_layout_unit indent, line_indents[2], split_measure, row_height, table_spaces[2],
        span_measure;
} litryn_paragraph_setup;

/* A paragraph's inputs as one immutable record that every reader of them reads: its flow
 * inputs (setup), and what text placement reads besides, each zero where the paragraph has none:
 * - hanging_end: a list marker's end (nonzero only for a marker paragraph), from its column's
 *   start, before it where negative; hanging_gap: how far before the marker after it on its line it
 *   ends, where that one would stand over it; insets: the left and right insets its indent holds;
 * - cell_turn: its table cell's quarter turns counter-clockwise (`rotation`, LANGUAGE §8), and
 *   cell_edges the start and end of its cell's content from its column's left;
 * - nudges: how far right and down its lines stand from where the flow placed them (a figure's
 *   caption moved with its picture by the figure's `x` and `y`, LANGUAGE §5);
 * - object_width: the width of the object that stands in its empty line, which is placed as a line
 *   of that width;
 * - table_side: the room beside its table, which moves the whole cell on a right page where it is
 *   positive (`outside`) and on a left one where it is negative (`inside`), before any nudge;
 * - anchor: the edge of its column an object's lines go to once the text is set
 *   (litryn_publishing_flow_edge);
 * - split_from_right, split_gutter, split_left and split_width: its lanes'
 *   (litryn_publishing_flow_split, setup.split_lanes of them), the left and width those of an
 *   upright cell's content.
 * Whether a set of records has indents, lanes or turned cells is stated beside it
 * (LITRYN_PARAGRAPH_HAS_*). */
typedef struct litryn_paragraph_record
{
    litryn_paragraph_setup setup;
    litryn_layout_unit hanging_end, hanging_gap, insets[2], cell_edges[2], nudges[2];
    litryn_layout_unit object_width, table_side;
    litryn_layout_unit split_gutter, split_left, split_width;
    unsigned char cell_turn, anchor;
    bool split_from_right;
} litryn_paragraph_record;

typedef const litryn_paragraph_record *(*litryn_paragraph_record_fn)(void *user, size_t paragraph);

/* What a set of paragraph inputs has, a value it lacks being zero and never read: indents (with
 * hanging ends), first and end line indents, a table cell turned, keeps, lanes, row roles, spans,
 * the baseline grid, objects at a column's edge, first floors, box insets, table cells (with row
 * heights and cell edges), row spans, table spaces, nudges, object widths and table sides, kept
 * before-space, breaks and composers. Of a set of records only indents, lanes and turned cells are
 * stated. */
enum
{
    LITRYN_PARAGRAPH_HAS_INDENTS = 1u,
    LITRYN_PARAGRAPH_HAS_LINE_INDENTS = 2u,
    LITRYN_PARAGRAPH_HAS_TURNED_CELL = 4u,
    LITRYN_PARAGRAPH_HAS_KEEPS = 8u,
    LITRYN_PARAGRAPH_HAS_SPLITS = 16u,
    LITRYN_PARAGRAPH_HAS_ROW_ROLES = 32u,
    LITRYN_PARAGRAPH_HAS_SPANS = 64u,
    LITRYN_PARAGRAPH_HAS_GRID = 128u,
    LITRYN_PARAGRAPH_HAS_ANCHORS = 256u,
    LITRYN_PARAGRAPH_HAS_FIRST_FLOORS = 512u,
    LITRYN_PARAGRAPH_HAS_INSETS = 1024u,
    LITRYN_PARAGRAPH_HAS_CELLS = 2048u,
    LITRYN_PARAGRAPH_HAS_ROW_SPANS = 4096u,
    LITRYN_PARAGRAPH_HAS_TABLE_SPACES = 8192u,
    LITRYN_PARAGRAPH_HAS_NUDGES = 16384u,
    LITRYN_PARAGRAPH_HAS_SIDES = 32768u,
    LITRYN_PARAGRAPH_HAS_KEPT_BEFORE = 65536u,
    LITRYN_PARAGRAPH_HAS_BREAKS = 131072u,
    LITRYN_PARAGRAPH_HAS_COMPOSERS = 262144u
};

#endif
