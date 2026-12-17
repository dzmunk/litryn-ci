#ifndef LITRYN_PAGINATION_H
#define LITRYN_PAGINATION_H
#include "block_layout.h"
#include "page_geometry.h"

/* Private logical content pages. Signed Q31.32 inches, positive downward;
 * page-local origin zero. No width, margins, paper/device or reflow semantics. */
typedef struct litryn_pagination_request
{
    const litryn_block_layout_result *layout;
    litryn_layout_unit page_block_extent; /* Strictly positive usable capacity. */
} litryn_pagination_request;

typedef struct litryn_pagination_page
{
    size_t first_line, line_count;
    litryn_layout_unit flow_start, flow_end, block_extent;
    bool blank, overfull;
} litryn_pagination_page;

typedef struct litryn_pagination_line
{
    size_t input_line; /* Index into the borrowed block-layout lines. */
    size_t page, paragraph;
    litryn_layout_unit block_start, baseline, block_end; /* Page-local. */
} litryn_pagination_line;

typedef struct litryn_pagination_work
{
    size_t pages, lines, blank_pages, overfull_pages;
    size_t nominal_boundaries, snapped_boundaries;
    size_t exact_line_start_boundaries, exact_line_end_boundaries;
    size_t lines_examined; /* Lines loaded once by the monotone cursor, after validation. */
    size_t max_lines_per_page;
} litryn_pagination_work;

typedef struct litryn_pagination_result litryn_pagination_result;

typedef struct litryn_pagination_report
{
    litryn_pagination_result *result;
    litryn_pagination_work work;
} litryn_pagination_report;

typedef struct litryn_pagination_view
{
    const litryn_block_layout_result *layout;
    litryn_layout_unit page_block_extent;
    const litryn_pagination_page *pages;
    size_t page_count;
    const litryn_pagination_line *lines;
    size_t line_count;
} litryn_pagination_view;

/* Partitions the complete block interval, retaining all spacing, including blank
 * pages. Lines are atomic: a cutting nominal boundary moves to the line start;
 * an oversized line at page start produces one overfull page. No callbacks.
 * Owns only result/page/line storage, borrows layout; destroy before layout.
 * Complete lower topology is validated first. Every failure leaves report
 * untouched. Invalid topology/request is INVALID_ARGUMENT; arithmetic/output
 * count overflow is LIMIT. Known line storage is reserved once; pages grow
 * geometrically. Zero flow extent yields no pages or lines. */
litryn_result litryn_pagination_build(litryn_allocator, const litryn_pagination_request *,
                                      litryn_pagination_report *);
void litryn_pagination_destroy(litryn_pagination_result *);
litryn_result litryn_pagination_get(const litryn_pagination_result *, litryn_pagination_view *);

/* Finite authored frame-thread placement. This assesses a composed story; it
 * does not rebreak text or grant editing authority. Width mismatches are explicit
 * and must be recomposed before any placement is published. */
typedef struct litryn_publishing_flow_position
{
    size_t column;                  /* column_count is the virtual overset suffix. */
    litryn_layout_unit block_start; /* Column-local; virtual suffix has its own origin. */
    size_t
        lane; /* A split paragraph's lane in the column (litryn_publishing_flow_split); else 0. */
} litryn_publishing_flow_position;

/* A paragraph's lanes (`split`, LANGUAGE §4): `lanes` (zero: none, else 2 or more) of one width,
 * `gutter` apart, side by side in their area in each column it stands in, the first at the area's
 * left, or at its right for a right-to-left paragraph. The area is the column, or, `width`
 * nonzero, a table cell's content (LANGUAGE "Where blocks stand"), `width` wide from `left` past
 * the column's left. A lane's width is the area's (the narrowest column's of the thread for a
 * column) less its gutters, over the lanes, rounded down; each lane sets the paragraph's lines as
 * a column of that width would, indent included. Its lines fill a lane from the column position
 * the paragraph reached, one after another, then the next lane from that same position. */
typedef struct litryn_publishing_flow_split
{
    unsigned lanes;
    bool from_right;
    litryn_layout_unit gutter;
    litryn_layout_unit left, width;
} litryn_publishing_flow_split;

/* A region made as composition proceeded (`span`, LANGUAGE §4; litryn_paragraph_band): of the
 * graph frame `frame`, `columns` of its columns from `first_column`, `measure` wide from the
 * first's left edge or, `from_right`, to the last's right, `top` below their top and `extent` high
 * (litryn_publishing_region_materialize). columns zero: a plain column at its full height. */
typedef struct litryn_publishing_flow_region
{
    size_t frame, first_column, columns;
    bool from_right;
    litryn_layout_unit measure, top, extent;
} litryn_publishing_flow_region;

/* A lane's width (litryn_publishing_flow_split) in a thread whose narrowest column is `measure`,
 * or in its cell; zero when the lanes and gutters do not fit. */
static inline litryn_layout_unit litryn_publishing_lane_width(litryn_layout_unit measure,
                                                              litryn_publishing_flow_split split)
{
    if (split.width)
    {
        measure = split.width;
    }
    const litryn_layout_unit gaps = (litryn_layout_unit)(split.lanes - 1u);
    if (split.lanes < 2 || split.gutter < 0 || (gaps && split.gutter > INT64_MAX / gaps) ||
        measure <= gaps * split.gutter)
    {
        return 0;
    }
    return (measure - gaps * split.gutter) / (litryn_layout_unit)split.lanes;
}

typedef struct litryn_publishing_flow_keep
{
    unsigned char minimum_before, minimum_after; /* 0/1 unrestricted, maximum 8. */
    /* Zero: none; else its last line stands in the column of the next paragraph's first
     * with_next lines (all of them when it has fewer), any count. */
    unsigned with_next;
    /* Its lines in one column, unless it opens its keep group at a column's top. */
    bool together;
} litryn_publishing_flow_keep;

/* A balanced frame (`column-balance`, LANGUAGE §5; litryn_paragraph_optimizer_view.balance):
 * columns [first_column, + column_count), two or more and every column of one frame, each holding
 * `extent`, less than its box holds. column_count zero: none. */
typedef struct litryn_publishing_flow_balance
{
    size_t first_column, column_count;
    litryn_layout_unit extent;
} litryn_publishing_flow_balance;

/* A paragraph's place in a table (LANGUAGE §8), litryn_publishing_flow_plan.cells: the same bits
 * as litryn_paragraph_flow.cells (text layout checks they agree), so every paragraph of a cell is
 * nonzero, one that neither opens nor closes anything too. */
enum
{
    LITRYN_PUBLISHING_CELL_OPENS = 1,
    LITRYN_PUBLISHING_ROW_OPENS = 2,
    LITRYN_PUBLISHING_CELL_CLOSES = 4,
    LITRYN_PUBLISHING_ROW_CLOSES = 8,
    LITRYN_PUBLISHING_TABLE_OPENS = 16,
    LITRYN_PUBLISHING_TABLE_CLOSES = 32,
    LITRYN_PUBLISHING_CELL_ALIGN_SHIFT = 6,
    LITRYN_PUBLISHING_CELL_TOP = 1 << LITRYN_PUBLISHING_CELL_ALIGN_SHIFT
};

/* A row's part of its table (litryn_publishing_flow_plan.row_roles; litryn_paragraph_flow's). */
enum
{
    LITRYN_PUBLISHING_ROW_BODY = 0,
    LITRYN_PUBLISHING_ROW_HEADER = 1,
    LITRYN_PUBLISHING_ROW_FOOTER = 2
};

/* A column's footnote area (LANGUAGE §8; litryn_publishing_flow_plan.areas): the thread column
 * it is the foot of, and its height, below the plan's note_gap. */
typedef struct litryn_publishing_flow_area
{
    size_t column;
    litryn_layout_unit height;
} litryn_publishing_flow_area;

typedef struct litryn_publishing_flow_plan
{
    const litryn_publishing_flow_position *positions;
    size_t line_count;
    /* Resolved input-paragraph transitions, with the same meaning as the
     * frame producer: 0 continue, 1 column, 2 frame, 3 page, 4 left page, 5 right
     * page (the column box's side); one the position
     * already satisfies does nothing. The complete paragraph inventory
     * (including empty records) must match. */
    const unsigned char *break_before;
    size_t break_count;
    const size_t *start_regions; /* Resolved floors, applied before before-spacing. */
    size_t start_region_count;
    const litryn_publishing_flow_keep *keeps; /* Independently checked on placed lines. */
    size_t keep_count;
    /* Same per-input-paragraph indents and hanging marker ends as text layout. */
    const litryn_layout_unit *indents, *hanging_ends;
    size_t indent_count;
    /* Optional per-input-paragraph drop caps (litryn_paragraph_flow.cap_lines): a cap's lines
     * after its first are narrowed by its width, and a footnote's paragraph shorter than its cap
     * ends its pitch per missing line below its last line. */
    const unsigned char *cap_lines;
    const litryn_layout_unit *cap_widths, *cap_pitches;
    size_t cap_count;
    /* Optional with indents, two per input paragraph (litryn_paragraph_flow.line_indents): a
     * paragraph's first line is narrowed by the first, signed. */
    const litryn_layout_unit *line_indents;
    /* Optional, one per input paragraph (litryn_paragraph_flow.kept_before): the part of its
     * before-space, at most all of it, a column's top keeps, a paragraph box's top inset. */
    const litryn_layout_unit *kept_before;
    /* The story opens a page of its own (a paginate's text, litryn_paragraph_flow.opens_page):
     * the first column's top keeps the before-space as after an explicit page break. */
    bool opens_page;
    /* Optional: the frame whose columns balance, which must hold the last line with nothing
     * overset. Its columns hold its extent wherever a column's box would: fit, spacing cuts and
     * tops. */
    litryn_publishing_flow_balance balance;
    /* Optional, one per input paragraph: its lanes (litryn_publishing_flow_split). */
    const litryn_publishing_flow_split *splits;
    size_t split_count;
    /* Optional with keeps, one per input paragraph: its place in a table (LANGUAGE §8,
     * litryn_paragraph_flow.cells) and a row's least height. A row's cells stand side by side
     * from its top in one column; once its height is known, a cell aligned to the center or the
     * bottom moves its placed lines down by the half or the whole of what it leaves, a half
     * rounded down. NULL: none. */
    const unsigned char *cells;
    const litryn_layout_unit *row_heights;
    /* Optional with cells, two per input paragraph: the space above the table it opens and below
     * the one it closes (litryn_paragraph_flow.table_spaces). NULL: none. */
    const litryn_layout_unit *table_spaces;
    /* Optional with cells, one per input paragraph: its row's part of its table,
     * LITRYN_PUBLISHING_ROW_*; NULL: every row a body row. Checked apart from the optimizer: the
     * header rows' extent is measured where they stand, in one column, from the first's top to
     * the last's foot; a body row after a body row in another column opens a part at that
     * column's top, its rows below that extent (left for the header rows repeated there); the
     * footer rows' extent, measured as theirs, must fit below the last row of every part before a
     * break (where they are repeated). */
    const unsigned char *row_roles;
    /* Optional with cells, one per input paragraph: the rows its cell spans when more than one
     * (zero: one). Checked as the optimizer places it: a spanning cell stands from its row's top
     * and ends no lower than the last row it spans, whose cells it then aligns within. */
    const unsigned *row_spans;
    /* Optional with cells, one per input paragraph: a quarter-turned cell's measure
     * (litryn_paragraph_flow.cell_measures), zero for every other. Its lines stand from its row's
     * top down, one after another with its paragraphs' whole spacing, unbounded by the column,
     * their measure it less their indents; they leave the column where the row's top is, and the
     * cell ends its top inset, measure and bottom inset below the row's top, as an upright cell
     * ends below its last line: a cell aligned to the center or bottom moves them by the half or
     * the whole of what the row leaves below that end. */
    const litryn_layout_unit *cell_measures;
    /* Optional with spans (`span`): the regions the positions name, as composition made them, in
     * thread order, each frame's bands from its top down, a band of columns a region per column
     * and a span band one; and per input paragraph the columns it spans (zero or one: none), which
     * its lines' regions hold, a frame of fewer columns all of them. A paragraph of another
     * class than the region holding the cursor closes that band and starts in the next; a band
     * change ends a keep-with-next chain, and a span region below another band keeps its
     * before-space. */
    const litryn_publishing_flow_region *regions;
    size_t region_count;
    const unsigned *span_columns;
    size_t span_count;
    /* Optional, grid_count the input paragraphs: whether each one stands on the document's
     * baseline grid (the publishing model's, LANGUAGE §4). An aligned paragraph's lines stand
     * where litryn_layout_grid_place puts them from their column's grid origin (its top within its
     * frame: a span band's top, else zero), except a table's, those beside a drop cap after its
     * first, a marker's and the virtual suffix's; a split paragraph's band top likewise, each
     * with grid_tolerance (text layout's LITRYN_LAYOUT_GRID_TOLERANCE). */
    const bool *grid_align;
    size_t grid_count;
    litryn_layout_unit grid_tolerance;
    /* Optional footnotes (LANGUAGE §8): the areas, one per column at most, columns ascending,
     * each appended after the thread's columns as a column of its own at its column's foot, as
     * wide as the thread's narrowest column from its left, note_gap and then `height` of note
     * lines, which holds its text above it; the notes' lines
     * name those columns (the thread's columns and then the areas, the virtual suffix after both),
     * each line's block_start counted from the area's top, the gap included. note_count notes: the
     * line holding each one's mark (note_mark_lines) and its first line (note_starts). A note's
     * first line, placed, stands in the area of its mark's line's column, and the notes' lines
     * follow one another through the areas; all of them are unplaced when any text line is. */
    const litryn_publishing_flow_area *areas;
    size_t area_count;
    litryn_layout_unit note_gap;
    const size_t *note_mark_lines, *note_starts;
    size_t note_count;
    size_t note_paragraph; /* The bodies' first paragraph, the text's paragraphs before it. */
    /* Optional, anchor_count the input paragraphs: 1 for a paragraph of an object at its column's
     * top, 2 at its bottom, zero otherwise (litryn_paragraph_flow.anchors, LANGUAGE §5). Its
     * lines are placed as written, then, a column at a time, each maximal run of consecutive lines
     * of one edge (no list marker among them) moves to the column's top or foot, stacked in
     * order, apart from what follows it by its last paragraph's after-space, cut to what the
     * column left below it, when its last line ends that paragraph; the column's other lines move
     * past the blocks, a marker with the line after it. The positions are checked after the move;
     * each block keeps with its anchor, the line after it (keeps). A table's lines move as any
     * other's. Not with footnotes, header or footer rows, lanes, spans, the grid or balance. */
    const unsigned char *anchors;
    size_t anchor_count;
    /* Optional, three per input paragraph (litryn_paragraph_flow.first_metrics): its cap height,
     * x-height and leading. A line at the top of a column of a frame with a `first-baseline`
     * (litryn_publishing_frame.first_baseline), in no band below its frame's top, of no split
     * paragraph, table or object at a column's edge and no drop cap's line after its first,
     * stands with its baseline that offset below the column's top, its own top above it by its
     * height above its baseline (above the column's top when that is more); then on the grid when
     * aligned. NULL: every line by its own height. */
    const litryn_layout_unit *first_metrics;
    /* Optional, one per input paragraph (litryn_paragraph_flow.first_floors): where the frame's
     * `first-baseline` is ascent, such a line stands with its baseline the larger of its
     * paragraph's floor and its content's ascent (litryn_line_geometry_line.content_ascent) below
     * the column's top; a negative floor, by its own height. NULL: by its own height. */
    const litryn_layout_unit *first_floors;
} litryn_publishing_flow_plan;

typedef struct litryn_publishing_flow_result litryn_publishing_flow_result;

typedef struct litryn_publishing_flow_request
{
    const litryn_publishing *publishing;
    size_t story;
    const litryn_block_layout_result *layout;
    /* Optional selected composer positions, borrowed during build. Without this
     * plan the operation assesses already composed lines at every tried width. */
    const litryn_publishing_flow_plan *plan;
    /* The text is placed as if no wrap reached it (litryn_text_layout_frames.wraps_ignored). */
    bool wraps_ignored;
    /* Optional, with a plan: the same story's last flow, of which only its own records are read
     * (the chains it borrowed may be gone), and the caller's proof that every paragraph but
     * [changed, changed + changed_count) has the inputs it had there, those after the range at
     * their index moved by its growth from changed_was: its block layout and composed lines, its
     * positions and its values in the plan. The flow then takes the last one's placement of the
     * paragraphs before the range, when the publishing model's columns, frames and the plan's
     * other values are the last flow's, places the range, and at each paragraph after it compares
     * the state placing carries into it with the state the last placement carried into the
     * paragraph it was; once they are equal it takes the rest of that placement, its lines moved
     * (PUBLISHING "Proportionate updates"). A last flow whose lines a later pass moved (vertical
     * alignment, objects at a column's edge) or a plan with objects at a column's edge, whose
     * places read later lines of their column, is not taken from. */
    const litryn_publishing_flow_result *previous;
    size_t changed, changed_count, changed_was;
} litryn_publishing_flow_request;

typedef struct litryn_publishing_flow_column
{
    litryn_publishing_column_box box;
    litryn_publishing_flow_region region; /* With spans, the region it is; else zero. */
    size_t first_line, line_count;
    litryn_layout_unit used;
    /* Footnotes (litryn_publishing_flow_plan.areas): a thread column's area and the gap above it,
     * which its text does not reach; an area column's thread column plus one, else zero. */
    litryn_layout_unit reserve;
    size_t area_of;
    /* A shaped frame's column: its outline's rings in the result's own list, read from the
     * publishing model (litryn_publishing_frame_outline), and its inset; count zero otherwise. */
    size_t outline_first, outline_count;
    litryn_layout_unit outline_inset;
    /* The outline wraps reaching it (litryn_publishing_wrap_outlines): their records in the
     * result's own list, their rings in its rings; count zero otherwise. */
    size_t wrap_first, wrap_count;
    /* A path frame's column: its path's chords in the result's own
     * list (litryn_publishing_flow_view.chords), read from the model
     * (litryn_publishing_frame_path), and its reach; chord_count zero otherwise. It holds one
     * line, at its top, at its whole width, with no spacing; glyph geometry bends it onto the
     * path. */
    size_t chord_first, chord_count;
    litryn_publishing_path path;
} litryn_publishing_flow_column;

typedef struct litryn_publishing_flow_line
{
    size_t input_line, column; /* SIZE_MAX column means unplaced; no geometry. */
    litryn_layout_unit block_start, baseline, block_end; /* Absolute page coordinates. */
    litryn_layout_unit required_measure; /* Zero when unplaced, never a guessed tail. */
    /* The box it is set in: its column's, or its lane's (litryn_publishing_flow_split) from the
     * top to the bottom of its paragraph's lines in that column; zero when unplaced. */
    litryn_layout_unit left, top, right, bottom;
    size_t lane;
    /* Beside a text wrap (litryn_publishing_wraps): its box is the interval the wraps meeting its
     * band leave in its column, from the column's top to its bottom, no lane. */
    bool wrapped;
} litryn_publishing_flow_line;

typedef struct litryn_publishing_flow_view
{
    const litryn_publishing *publishing;
    const litryn_block_layout_result *layout;
    size_t story;
    const litryn_publishing_flow_column *columns;
    size_t column_count;
    const litryn_publishing_flow_line *lines;
    size_t line_count, placed_lines;
    const litryn_path_chord *chords; /* Path frames' (litryn_publishing_flow_column.chord_*). */
    size_t chord_count;
    size_t first_width_mismatch; /* SIZE_MAX when every attempted column width agrees. */
    size_t mismatch_column;      /* First attempted column needing independent recomposition. */
    bool overset;                /* Unplaced source-bearing or strut/display-only lines remain. */
    litryn_publishing_flow_balance balance; /* The plan's; none without a plan. */
    /* The story's auto-size frame's measured text area (`grow`): from its column's top to the
     * lowest end of its placed lines, before vertical alignment moves them, and its footnote area
     * and gap; zero when it holds no line, -1 when no frame of the story grows. */
    litryn_layout_unit grown;
    /* With a previous flow (litryn_publishing_flow_request.previous): the paragraphs whose
     * placement was taken from it, and those placed, [placed_from, placed_end); else every
     * paragraph is placed and taken_paragraphs is zero. */
    size_t taken_paragraphs, placed_from, placed_end;
} litryn_publishing_flow_view;

/* Borrows immutable graph and complete block/geometry/composition chain. No
 * source/evaluation/font/policy callbacks. Story association is the producer's
 * responsibility, not inferred from equal text. Column order follows the thread,
 * then ascending column ordinal; page order and z order do not determine flow.
 * Spacing never crosses a column's end: the part that does not fit is cut. A
 * paragraph's before-space is dropped at a column's top (nothing used there yet),
 * except after an explicit page break (transition 3) or at the first column of a
 * plan that opens a page, and a plan's kept_before
 * part stays (LANGUAGE §7); in the virtual suffix spacing accumulates. Without
 * a plan there are no breaks and no kept part. Lines are indivisible: a line
 * that does not fit tries the next column, and the first unplaceable line leaves
 * the entire remaining suffix overset. No clipping or vertical overflow is paint.
 * Width mismatch leaves the result inspectable but NOT publishable. An explicit
 * composer plan instead supplies every selected column/start: actual widths,
 * height fit, spacing, monotone column order and overset cursor must match. It
 * may skip finite columns whose independently composed candidates did not fit;
 * this layer validates selected geometry, not the optimality of break choices. A plan's balanced
 * frame must be one frame's columns, of an extent below theirs, holding the last line with
 * nothing overset. All failures
 * leave *out unchanged and release staging. Destroy before both borrowed owners. */
litryn_result litryn_publishing_flow_build(litryn_allocator, const litryn_publishing_flow_request *,
                                           litryn_publishing_flow_result **);
void litryn_publishing_flow_destroy(litryn_publishing_flow_result *);
/* Whether two flows placed every line, column and paragraph alike: the oracle of a flow that took
 * from a previous one. */
bool litryn_publishing_flow_equal(const litryn_publishing_flow_result *,
                                  const litryn_publishing_flow_result *);
/* The flow read from `publishing`, a graph made from the same source as the one it was built
 * from (the same content, so the same pages, frames and columns), which it now borrows instead. */
void litryn_publishing_flow_rebind(litryn_publishing_flow_result *, const litryn_publishing *);
litryn_result litryn_publishing_flow_get(const litryn_publishing_flow_result *,
                                         litryn_publishing_flow_view *);
#endif
