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
     * of its region, where moving on gains nothing: it then breaks as any paragraph. */
    bool together;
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

/* Room at the right of a block placed at the left. Positive moves the block on
 * a right page (outside), negative on a left page (inside). A table moves the
 * entire cell, independently of any object in it. */
typedef struct litryn_glyph_side_offset
{
    litryn_layout_unit object, table;
} litryn_glyph_side_offset;

/* A paragraph's layout inputs as its story's caller states them (litryn_text_layout_frames), each
 * zero where the paragraph has none; whether the set has one is stated beside them
 * (LITRYN_PARAGRAPH_HAS_*). The fields are those of litryn_paragraph_setup and
 * litryn_paragraph_record of the same names, and: keep, its keeps; side, its side offsets;
 * split_gutter, its lanes' gutter; cell_edges, the start and end of its cell's content from its
 * column's left; hanging_end, a list marker's end. */
typedef struct litryn_paragraph_inputs
{
    litryn_paragraph_block_space spacing;
    litryn_paragraph_keep keep;
    litryn_glyph_side_offset side;
    litryn_layout_unit kept_before, first_floor, indent, hanging_end, insets[2], line_indents[2],
        split_gutter, row_height, table_spaces[2], cell_edges[2], nudges[2];
    unsigned split_lanes, span_columns, row_span;
    unsigned char break_before, cell, row_role, cell_turn, anchor;
    bool line_oriented, grid_align;
    bool opens_first; /* Its break opens a first page (a break-before declaration). */
} litryn_paragraph_inputs;

/* The most words of a paragraph's identity a setup record holds (litryn_paragraph_setup). */
#define LITRYN_PARAGRAPH_SETUP_WORDS 18u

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
    litryn_u64 identity[LITRYN_PARAGRAPH_SETUP_WORDS]; /* Keys read identity_words of them. */
    /* Its leading in em (litryn_line_geometry_strut.leading) where its text's sizes give its lines
     * other leadings than its strut, which keys read too; an em of zero for every other. */
    litryn_quantity_length leading;
    /* The flow's break_before, line_oriented, indents, line_indents (first, end), split_lanes and
     * split_measures, cells, row_heights, table_spaces (above, below), row_roles, row_spans,
     * span_columns, span_right, span_measures, grid_align and anchors entries. */
    unsigned char break_before, cell, row_role, anchor;
    bool line_oriented, span_right, grid_align;
    unsigned split_lanes, row_span, span_columns;
    litryn_layout_unit indent, line_indents[2], split_measure, row_height, table_spaces[2],
        span_measure;
} litryn_paragraph_setup;

/* A paragraph's inputs as one immutable record that every reader of them reads: its flow
 * inputs (setup), and what text placement reads besides, each zero where the paragraph has none:
 * - hanging_end: a list marker's end (nonzero only for a marker paragraph), from its column's
 *   start; insets: the left and right insets its indent holds;
 * - cell_turn: its table cell's quarter turns counter-clockwise (`rotation`, LANGUAGE §8), and
 *   cell_edges the start and end of its cell's content from its column's left;
 * - nudges: how far right and down its lines stand from where the flow placed them (a figure's
 *   caption moved with its picture by the figure's `x` and `y`, LANGUAGE §5);
 * - side: its side offsets, applied at placement before any nudge;
 * - frame_keep: its keeps as its frames state them, which placement checks (setup.keep is the
 *   composer's, none in a footnote's body);
 * - split_from_right, split_gutter, split_left and split_width: its lanes'
 *   (litryn_publishing_flow_split, setup.split_lanes of them), the left and width those of an
 *   upright cell's content.
 * Whether a set of records has some of them is stated beside them (LITRYN_PARAGRAPH_HAS_*). */
typedef struct litryn_paragraph_record
{
    litryn_paragraph_setup setup;
    litryn_layout_unit hanging_end, insets[2], cell_edges[2], nudges[2];
    litryn_glyph_side_offset side;
    litryn_paragraph_keep frame_keep;
    litryn_layout_unit split_gutter, split_left, split_width;
    unsigned char cell_turn;
    bool split_from_right;
} litryn_paragraph_record;

typedef const litryn_paragraph_record *(*litryn_paragraph_record_fn)(void *user, size_t paragraph);

/* What a set of paragraph records or inputs has where a reader reads its presence, not only each
 * one's values (which are zero without it): indents (with hanging ends), first and end line
 * indents, a table cell turned, frame keeps, lanes, row roles, spans, the baseline grid, objects
 * at a column's edge, first metrics and first floors; and of inputs only: box insets, table
 * cells (with row heights and cell edges), row spans, table spaces, nudges, side offsets, kept
 * before-space, breaks and composers. */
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
    LITRYN_PARAGRAPH_HAS_FIRST_METRICS = 512u,
    LITRYN_PARAGRAPH_HAS_FIRST_FLOORS = 1024u,
    LITRYN_PARAGRAPH_HAS_INSETS = 2048u,
    LITRYN_PARAGRAPH_HAS_CELLS = 4096u,
    LITRYN_PARAGRAPH_HAS_ROW_SPANS = 8192u,
    LITRYN_PARAGRAPH_HAS_TABLE_SPACES = 16384u,
    LITRYN_PARAGRAPH_HAS_NUDGES = 32768u,
    LITRYN_PARAGRAPH_HAS_SIDES = 65536u,
    LITRYN_PARAGRAPH_HAS_KEPT_BEFORE = 131072u,
    LITRYN_PARAGRAPH_HAS_BREAKS = 262144u,
    LITRYN_PARAGRAPH_HAS_COMPOSERS = 524288u
};

#endif
